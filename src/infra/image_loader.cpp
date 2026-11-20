#include "infra/image_loader.hpp"

#include "infra/constants.hpp"
#include "infra/logging.hpp"
#include "infra/paths.hpp"

#include <curl/curl.h>

#include <atomic>
#include <condition_variable>
#include <filesystem>
#include <fstream>
#include <list>
#include <mutex>
#include <optional>
#include <queue>
#include <sstream>
#include <thread>
#include <unordered_map>
#include <vector>

namespace jf {
namespace {

namespace fs = std::filesystem;

size_t write_vec(char* ptr, size_t size, size_t nmemb, void* userdata) {
  auto* out = static_cast<std::vector<uint8_t>*>(userdata);
  const size_t n = size * nmemb;
  constexpr size_t kCap =
      static_cast<size_t>(constants::kImageMaxDownloadBytes) + 1024;
  if (out->size() + n > kCap) {
    return 0;  // abort transfer
  }
  out->insert(out->end(), reinterpret_cast<uint8_t*>(ptr),
              reinterpret_cast<uint8_t*>(ptr) + n);
  return n;
}

std::string cache_key(const std::string& url, int max_width) {
  // FNV-1a 64-bit — stable, no crypto dependency.
  std::uint64_t hash = 14695981039346656037ull;
  auto mix = [&](unsigned char c) {
    hash ^= c;
    hash *= 1099511628211ull;
  };
  for (unsigned char c : url) {
    mix(c);
  }
  mix(0);
  mix(static_cast<unsigned char>(max_width & 0xff));
  mix(static_cast<unsigned char>((max_width >> 8) & 0xff));
  std::ostringstream oss;
  oss << std::hex << hash;
  return oss.str();
}

struct Job {
  std::string url;
  int max_width = 0;
  ImageLoader::DoneCb done;
  ImageLoader::Generation generation;
  std::uint64_t expected_gen = 0;
  std::string key;
};

class ImageLoaderService {
 public:
  static ImageLoaderService& instance() {
    static ImageLoaderService svc;
    return svc;
  }

  ImageLoader::Generation make_generation() {
    return std::make_shared<std::atomic<std::uint64_t>>(0);
  }

  void clear_memory() {
    std::lock_guard<std::mutex> lock(cache_mutex_);
    memory_.clear();
    lru_.clear();
  }

  void enqueue(Job job) {
    {
      std::lock_guard<std::mutex> lock(cache_mutex_);
      if (auto hit = memory_get(job.key)) {
        deliver(std::move(job), std::move(*hit));
        return;
      }
    }

    bool start_worker = false;
    {
      std::lock_guard<std::mutex> lock(jobs_mutex_);
      auto& waiters = inflight_[job.key];
      start_worker = waiters.empty();
      waiters.push_back(std::move(job));
      if (start_worker) {
        // Queue the cache key once; additional waiters coalesce onto it.
        jobs_.push(waiters.front().key);
      }
    }
    if (start_worker) {
      jobs_cv_.notify_one();
    }
  }

 private:
  ImageLoaderService() {
    static std::once_flag curl_once;
    std::call_once(curl_once, [] { curl_global_init(CURL_GLOBAL_DEFAULT); });
    Paths::ensure_dir(Paths::image_cache_dir());
    workers_.reserve(static_cast<size_t>(constants::kImageDownloadWorkers));
    for (int i = 0; i < constants::kImageDownloadWorkers; ++i) {
      workers_.emplace_back([this] { worker_loop(); });
    }
  }

  ~ImageLoaderService() {
    {
      std::lock_guard<std::mutex> lock(jobs_mutex_);
      stopping_ = true;
    }
    jobs_cv_.notify_all();
    for (auto& t : workers_) {
      if (t.joinable()) {
        t.join();
      }
    }
  }

  ImageLoaderService(const ImageLoaderService&) = delete;
  ImageLoaderService& operator=(const ImageLoaderService&) = delete;

  void worker_loop() {
    while (true) {
      std::string key;
      {
        std::unique_lock<std::mutex> lock(jobs_mutex_);
        jobs_cv_.wait(lock, [this] { return stopping_ || !jobs_.empty(); });
        if (stopping_ && jobs_.empty()) {
          return;
        }
        key = std::move(jobs_.front());
        jobs_.pop();
      }
      process(std::move(key));
    }
  }

  void process(std::string key) {
    Job sample;
    {
      std::lock_guard<std::mutex> lock(jobs_mutex_);
      auto it = inflight_.find(key);
      if (it == inflight_.end() || it->second.empty()) {
        return;
      }
      sample.url = it->second.front().url;
      sample.max_width = it->second.front().max_width;
      sample.key = key;
    }

    Glib::RefPtr<Gdk::Pixbuf> pix;
    {
      std::lock_guard<std::mutex> lock(cache_mutex_);
      if (auto hit = memory_get(key)) {
        pix = std::move(*hit);
      }
    }

    if (!pix) {
      std::vector<uint8_t> bytes;
      const auto disk_path = Paths::image_cache_dir() / (key + ".img");
      if (read_disk(disk_path, bytes) && !bytes.empty()) {
        pix = decode(bytes, sample.max_width);
        if (pix) {
          memory_put(key, pix);
        }
      }
      if (!pix) {
        bytes.clear();
        if (download(sample.url, bytes) && !bytes.empty()) {
          write_disk(disk_path, bytes);
          pix = decode(bytes, sample.max_width);
          if (pix) {
            memory_put(key, pix);
          }
        }
      }
    }

    std::vector<Job> waiters;
    {
      std::lock_guard<std::mutex> lock(jobs_mutex_);
      auto it = inflight_.find(key);
      if (it != inflight_.end()) {
        waiters = std::move(it->second);
        inflight_.erase(it);
      }
    }
    for (auto& job : waiters) {
      deliver(std::move(job), pix);
    }
  }

  static bool download(const std::string& url, std::vector<uint8_t>& out) {
    CURL* curl = curl_easy_init();
    if (!curl) {
      JF_LOG_WARN("image", "curl_init_failed");
      return false;
    }
    curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, write_vec);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &out);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, constants::kImageFetchTimeoutSec);
    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(curl, CURLOPT_PROTOCOLS_STR, "http,https");
    curl_easy_setopt(curl, CURLOPT_MAXFILESIZE_LARGE,
                     static_cast<curl_off_t>(constants::kImageMaxDownloadBytes));
    curl_easy_setopt(curl, CURLOPT_USERAGENT, "jellyfin-cpp/" JF_CPP_VERSION);
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    const CURLcode rc = curl_easy_perform(curl);
    long http = 0;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &http);
    curl_easy_cleanup(curl);
    if (rc != CURLE_OK) {
      JF_LOG_WARN("image", "fetch_failed", "err", curl_easy_strerror(rc));
      out.clear();
      return false;
    }
    if (http >= 400) {
      JF_LOG_WARN("image", "http_error", "http", static_cast<long long>(http));
      out.clear();
      return false;
    }
    return true;
  }

  static Glib::RefPtr<Gdk::Pixbuf> decode(const std::vector<uint8_t>& bytes,
                                          int max_width) {
    if (bytes.empty()) {
      return {};
    }
    try {
      auto loader = Gdk::PixbufLoader::create();
      loader->write(bytes.data(), bytes.size());
      loader->close();
      auto pixbuf = loader->get_pixbuf();
      if (!pixbuf) {
        return {};
      }
      if (max_width > 0 && pixbuf->get_width() > max_width) {
        const int w = pixbuf->get_width();
        const int h = std::max(1, pixbuf->get_height());
        const int nh = std::max(1, h * max_width / w);
        pixbuf = pixbuf->scale_simple(max_width, nh, Gdk::INTERP_BILINEAR);
      }
      return pixbuf;
    } catch (const std::exception& exc) {
      JF_LOG_WARN("image", "decode_failed", "err", exc.what());
      return {};
    } catch (...) {
      JF_LOG_WARN("image", "decode_failed", "err", "unknown");
      return {};
    }
  }

  static bool read_disk(const fs::path& path, std::vector<uint8_t>& out) {
    std::error_code ec;
    if (!fs::exists(path, ec) || ec) {
      return false;
    }
    std::ifstream in(path, std::ios::binary);
    if (!in) {
      return false;
    }
    in.seekg(0, std::ios::end);
    const auto sz = in.tellg();
    if (sz <= 0 || sz > constants::kImageMaxDownloadBytes) {
      return false;
    }
    in.seekg(0, std::ios::beg);
    out.resize(static_cast<size_t>(sz));
    in.read(reinterpret_cast<char*>(out.data()), sz);
    return static_cast<bool>(in);
  }

  static void write_disk(const fs::path& path, const std::vector<uint8_t>& bytes) {
    if (bytes.empty()) {
      return;
    }
    Paths::ensure_dir(path.parent_path());
    const auto tmp = path.string() + ".tmp";
    {
      std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
      if (!out) {
        return;
      }
      out.write(reinterpret_cast<const char*>(bytes.data()),
                static_cast<std::streamsize>(bytes.size()));
      if (!out) {
        return;
      }
    }
    std::error_code ec;
    fs::rename(tmp, path, ec);
    if (ec) {
      fs::remove(tmp, ec);
    }
  }

  std::optional<Glib::RefPtr<Gdk::Pixbuf>> memory_get(const std::string& key) {
    auto it = memory_.find(key);
    if (it == memory_.end()) {
      return std::nullopt;
    }
    lru_.erase(it->second.second);
    lru_.push_front(key);
    it->second.second = lru_.begin();
    return it->second.first;
  }

  void memory_put(const std::string& key, Glib::RefPtr<Gdk::Pixbuf> pix) {
    if (!pix) {
      return;
    }
    std::lock_guard<std::mutex> lock(cache_mutex_);
    auto it = memory_.find(key);
    if (it != memory_.end()) {
      lru_.erase(it->second.second);
      memory_.erase(it);
    }
    lru_.push_front(key);
    memory_[key] = {std::move(pix), lru_.begin()};
    while (memory_.size() > constants::kImageMemoryCacheEntries) {
      const auto& old = lru_.back();
      memory_.erase(old);
      lru_.pop_back();
    }
  }

  void deliver(Job job, Glib::RefPtr<Gdk::Pixbuf> pix) {
    if (!job.done) {
      return;
    }
    Glib::signal_idle().connect_once(
        [job = std::move(job), pix = std::move(pix)]() mutable {
          if (job.generation &&
              job.generation->load() != job.expected_gen) {
            return;
          }
          try {
            job.done(std::move(pix));
          } catch (const std::exception& exc) {
            JF_LOG_ERROR("image", "callback_failed", "err", exc.what());
          } catch (...) {
            JF_LOG_ERROR("image", "callback_failed", "err", "unknown");
          }
        });
  }

  using LruList = std::list<std::string>;
  using CacheEntry =
      std::pair<Glib::RefPtr<Gdk::Pixbuf>, LruList::iterator>;

  std::mutex cache_mutex_;
  LruList lru_;
  std::unordered_map<std::string, CacheEntry> memory_;

  std::mutex jobs_mutex_;
  std::condition_variable jobs_cv_;
  std::queue<std::string> jobs_;
  std::unordered_map<std::string, std::vector<Job>> inflight_;
  bool stopping_ = false;
  std::vector<std::thread> workers_;
};

}  // namespace

ImageLoader::Generation ImageLoader::make_generation() {
  return ImageLoaderService::instance().make_generation();
}

void ImageLoader::load_url(const std::string& url, int max_width, DoneCb done,
                           Generation generation, std::uint64_t expected_gen) {
  if (url.empty() || !done) {
    return;
  }
  if (generation && generation->load() != expected_gen) {
    return;
  }
  Job job;
  job.url = url;
  job.max_width = max_width;
  job.done = std::move(done);
  job.generation = std::move(generation);
  job.expected_gen = expected_gen;
  job.key = cache_key(url, max_width);
  ImageLoaderService::instance().enqueue(std::move(job));
}

void ImageLoader::clear_memory_cache() {
  ImageLoaderService::instance().clear_memory();
}

}  // namespace jf
