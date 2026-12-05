#include "jellyfin/client.hpp"

#include "infra/constants.hpp"
#include "infra/logging.hpp"
#include "jellyfin/parse.hpp"
#include "model/playback_quality.hpp"

#include <chrono>
#include <curl/curl.h>

#include <algorithm>
#include <cctype>
#include <sstream>
#include <stdexcept>

namespace jf::api {
namespace {

struct WriteBuf {
  std::string* out = nullptr;
  bool overflow = false;
};

size_t write_cb(char* ptr, size_t size, size_t nmemb, void* userdata) {
  auto* buf = static_cast<WriteBuf*>(userdata);
  if (!buf || !buf->out) {
    return 0;
  }
  const size_t n = size * nmemb;
  if (buf->out->size() + n > jf::constants::kHttpMaxResponseBytes) {
    buf->overflow = true;
    return 0;
  }
  buf->out->append(ptr, n);
  return n;
}

std::string trim_ws(std::string s) {
  auto not_space = [](unsigned char c) { return !std::isspace(c); };
  s.erase(s.begin(), std::find_if(s.begin(), s.end(), not_space));
  s.erase(std::find_if(s.rbegin(), s.rend(), not_space).base(), s.end());
  return s;
}

std::string trim_slash(std::string url) {
  url = trim_ws(std::move(url));
  while (!url.empty() && url.back() == '/') {
    url.pop_back();
  }
  return url;
}

std::string ensure_scheme(std::string url) {
  url = trim_slash(std::move(url));
  if (url.empty()) {
    return url;
  }
  const auto lower = url;  // scheme check is ASCII
  if (lower.rfind("http://", 0) != 0 && lower.rfind("https://", 0) != 0) {
    url = "http://" + url;
  }
  return url;
}

std::string url_encode(CURL* curl, const std::string& value) {
  char* enc = curl_easy_escape(curl, value.c_str(), static_cast<int>(value.size()));
  std::string out = enc ? enc : value;
  if (enc) {
    curl_free(enc);
  }
  return out;
}

nlohmann::json device_profile_for_bitrate(int max_bitrate_bps) {
  const int cap = jf::effective_max_streaming_bitrate(max_bitrate_bps);
  const bool prefer_direct = max_bitrate_bps <= 0;
  return {
      {"Name", "jellyfin-cpp"},
      {"MaxStreamingBitrate", cap},
      {"MaxStaticBitrate", cap},
      {"MusicStreamingTranscodingBitrate", 192000},
      {"DirectPlayProfiles",
       prefer_direct
           ? nlohmann::json::array(
                 {{{"Type", "Video"},
                   {"Container",
                    "mp4,mkv,webm,avi,mov,m4v,ts,mpegts,wmv,asf,flv,3gp,mpg,"
                    "mpeg"}},
                  {{"Type", "Audio"},
                   {"Container", "mp3,aac,flac,wav,ogg,opus,wma,m4a"}}})
           : nlohmann::json::array(
                 // Keep audio DirectPlay; video goes through bitrate-limited
                 // transcoding when a quality cap is set.
                 {{{"Type", "Audio"},
                   {"Container", "mp3,aac,flac,wav,ogg,opus,wma,m4a"}}})},
      {"TranscodingProfiles",
       nlohmann::json::array(
           {{{"Type", "Video"},
             {"Container", "ts"},
             {"VideoCodec", "h264"},
             {"AudioCodec", "aac"},
             {"Protocol", "hls"},
             {"Context", "Streaming"},
             {"MaxAudioChannels", "6"}}})},
      {"ContainerProfiles", nlohmann::json::array()},
      {"CodecProfiles", nlohmann::json::array()},
      {"SubtitleProfiles",
       nlohmann::json::array({
           // Prefer embedded softsubs when Direct Playing the container.
           {{"Format", "srt"}, {"Method", "Embed"}},
           {{"Format", "subrip"}, {"Method", "Embed"}},
           {{"Format", "ass"}, {"Method", "Embed"}},
           {{"Format", "ssa"}, {"Method", "Embed"}},
           {{"Format", "vtt"}, {"Method", "Embed"}},
           {{"Format", "pgssub"}, {"Method", "Embed"}},
           {{"Format", "pgs"}, {"Method", "Embed"}},
           {{"Format", "dvdsub"}, {"Method", "Embed"}},
           {{"Format", "dvbsub"}, {"Method", "Embed"}},
           // Fall back to side-loaded text tracks (loaded via sub-add).
           {{"Format", "vtt"}, {"Method", "External"}},
           {{"Format", "srt"}, {"Method", "External"}},
           {{"Format", "ass"}, {"Method", "External"}},
           {{"Format", "ssa"}, {"Method", "External"}},
       })},
      {"ResponseProfiles", nlohmann::json::array()},
  };
}

}  // namespace

Client::Client() {
  static std::once_flag once;
  std::call_once(once, [] { curl_global_init(CURL_GLOBAL_DEFAULT); });
  device_.device_id = make_device_id();
  device_.version = JF_CPP_VERSION;
}

Client::~Client() = default;

std::string Client::base_url() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return base_url_;
}

std::string Client::access_token() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return token_;
}

std::string Client::user_id() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return user_id_;
}

DeviceInfo Client::device() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return device_;
}

void Client::set_base_url(std::string url) {
  std::lock_guard<std::mutex> lock(mutex_);
  base_url_ = ensure_scheme(std::move(url));
}

void Client::set_device(DeviceInfo device) {
  std::lock_guard<std::mutex> lock(mutex_);
  device_ = std::move(device);
  if (device_.device_id.empty()) {
    device_.device_id = make_device_id();
  }
  if (device_.version.empty()) {
    device_.version = JF_CPP_VERSION;
  }
}

void Client::set_token(std::string token, std::string user_id) {
  std::lock_guard<std::mutex> lock(mutex_);
  token_ = std::move(token);
  user_id_ = std::move(user_id);
}

std::pair<std::optional<nlohmann::json>, std::optional<ClientError>>
Client::request(const std::string& method, const std::string& path,
                const std::string& body, bool authed, long timeout_sec) {
  std::string base;
  std::string auth;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    base = base_url_;
    auth = authorization_header(device_, authed ? token_ : std::string{});
  }
  if (base.empty()) {
    return {std::nullopt, ClientError{"Server URL is not set", 0}};
  }

  const std::string url = base + path;
  CURL* curl = curl_easy_init();
  if (!curl) {
    return {std::nullopt, ClientError{"curl_easy_init failed", 0}};
  }

  std::string response;
  WriteBuf write_buf{&response, false};
  struct curl_slist* headers = nullptr;
  headers = curl_slist_append(headers, ("Authorization: " + auth).c_str());
  headers = curl_slist_append(headers, "Accept: application/json");
  if (!body.empty()) {
    headers = curl_slist_append(headers, "Content-Type: application/json");
  }

  const long timeout =
      timeout_sec > 0 ? timeout_sec : jf::constants::kHttpTimeoutSec;

  curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
  curl_easy_setopt(curl, CURLOPT_CUSTOMREQUEST, method.c_str());
  curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
  curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, write_cb);
  curl_easy_setopt(curl, CURLOPT_WRITEDATA, &write_buf);
  curl_easy_setopt(curl, CURLOPT_TIMEOUT, timeout);
  curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
  curl_easy_setopt(curl, CURLOPT_PROTOCOLS_STR, "http,https");
  curl_easy_setopt(curl, CURLOPT_USERAGENT, "jellyfin-cpp/" JF_CPP_VERSION);
  curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
  curl_easy_setopt(curl, CURLOPT_MAXFILESIZE_LARGE,
                   static_cast<curl_off_t>(jf::constants::kHttpMaxResponseBytes));
  if (!body.empty()) {
    curl_easy_setopt(curl, CURLOPT_POSTFIELDS, body.c_str());
    curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE, body.size());
  }

  const auto started = std::chrono::steady_clock::now();
  const CURLcode rc = curl_easy_perform(curl);
  const long long duration_ms =
      std::chrono::duration_cast<std::chrono::milliseconds>(
          std::chrono::steady_clock::now() - started)
          .count();
  long status = 0;
  curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &status);
  curl_slist_free_all(headers);
  curl_easy_cleanup(curl);

  if (write_buf.overflow) {
    JF_LOG_WARN("http", "response_too_large", "method", method, "path", path,
                "http", static_cast<long long>(status));
    return {std::nullopt,
            ClientError{"Server response too large", status}};
  }
  if (rc != CURLE_OK) {
    JF_LOG_WARN("http", "request_failed", "method", method, "path", path, "err",
                curl_easy_strerror(rc), "http",
                static_cast<long long>(status), "duration_ms", duration_ms);
    return {std::nullopt,
            ClientError{std::string("Network error: ") + curl_easy_strerror(rc),
                        status}};
  }
  if (status < 200 || status >= 300) {
    std::string msg = "HTTP " + std::to_string(status);
    if (!response.empty()) {
      try {
        auto j = nlohmann::json::parse(response);
        if (j.contains("message") && j["message"].is_string()) {
          msg += ": " + j["message"].get<std::string>();
        }
      } catch (...) {
        if (response.size() < 200) {
          msg += ": " + response;
        }
      }
    }
    JF_LOG_WARN("http", "status_error", "method", method, "path", path,
                "http", static_cast<long long>(status), "err", msg,
                "duration_ms", duration_ms);
    return {std::nullopt, ClientError{msg, status}};
  }

  JF_LOG_DEBUG("http", "request", "method", method, "path", path, "http",
               static_cast<long long>(status), "bytes",
               static_cast<unsigned long long>(response.size()), "duration_ms",
               duration_ms);
  if (response.empty()) {
    return {nlohmann::json{}, std::nullopt};
  }
  try {
    return {nlohmann::json::parse(response), std::nullopt};
  } catch (const std::exception& exc) {
    JF_LOG_WARN("http", "json_parse_failed", "method", method, "path", path,
                "err", exc.what());
    return {std::nullopt,
            ClientError{std::string("JSON parse error: ") + exc.what(), status}};
  }
}

std::pair<std::optional<AuthResult>, std::optional<ClientError>>
Client::authenticate(const std::string& username, const std::string& password) {
  nlohmann::json body = {{"Username", username}, {"Pw", password}};
  auto [json, err] =
      request("POST", "/Users/AuthenticateByName", body.dump(), false);
  if (err) {
    return {std::nullopt, err};
  }
  AuthResult result = parse_auth_result(*json);
  if (result.access_token.empty() || result.user_id.empty()) {
    return {std::nullopt, ClientError{"Authentication response missing token", 0}};
  }
  set_token(result.access_token, result.user_id);
  return {result, std::nullopt};
}

std::pair<std::optional<std::string>, std::optional<ClientError>> Client::ping() {
  auto [json, err] = request("GET", "/System/Info/Public", {}, false);
  if (err) {
    // Fallback: System/Ping returns plain text
    auto [json2, err2] = request("GET", "/System/Ping", {}, false);
    if (err2) {
      return {std::nullopt, err};
    }
    return {std::string{"ok"}, std::nullopt};
  }
  std::string name;
  if (json->contains("ServerName") && (*json)["ServerName"].is_string()) {
    name = (*json)["ServerName"].get<std::string>();
  }
  return {name.empty() ? std::string{"ok"} : name, std::nullopt};
}

std::pair<std::optional<std::vector<MediaItem>>, std::optional<ClientError>>
Client::get_views() {
  std::string uid;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    uid = user_id_;
  }
  auto [json, err] = request("GET", "/Users/" + uid + "/Views");
  if (err) {
    return {std::nullopt, err};
  }
  return {parse_items(*json), std::nullopt};
}

std::pair<std::optional<std::vector<MediaItem>>, std::optional<ClientError>>
Client::get_resume(int limit) {
  std::string uid;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    uid = user_id_;
  }
  std::ostringstream path;
  path << "/Users/" << uid
       << "/Items/Resume?Limit=" << limit
       << "&MediaTypes=Video&Fields=Overview,PrimaryImageAspectRatio,BasicSyncInfo,"
          "UserData";
  auto [json, err] = request("GET", path.str());
  if (err) {
    return {std::nullopt, err};
  }
  return {parse_items(*json), std::nullopt};
}

std::pair<std::optional<std::vector<MediaItem>>, std::optional<ClientError>>
Client::get_latest(const std::string& parent_id, int limit) {
  std::string uid;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    uid = user_id_;
  }
  std::ostringstream path;
  path << "/Users/" << uid << "/Items/Latest?Limit=" << limit
       << "&Fields=Overview,PrimaryImageAspectRatio,BasicSyncInfo,UserData";
  if (!parent_id.empty()) {
    path << "&ParentId=" << parent_id;
  }
  auto [json, err] = request("GET", path.str());
  if (err) {
    return {std::nullopt, err};
  }
  // Latest returns a bare array
  return {parse_items(*json), std::nullopt};
}

std::pair<std::optional<std::vector<MediaItem>>, std::optional<ClientError>>
Client::get_items(const std::string& parent_id, const std::string& include_types,
                  int start, int limit) {
  std::string uid;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    uid = user_id_;
  }
  std::ostringstream path;
  const bool episodes = include_types.find("Episode") != std::string::npos;
  path << "/Users/" << uid << "/Items?ParentId=" << parent_id
       << "&StartIndex=" << start << "&Limit=" << limit
       << "&Recursive=false&SortBy="
       << (episodes ? "ParentIndexNumber,IndexNumber,SortName" : "SortName")
       << "&SortOrder=Ascending"
       << "&Fields=Overview,PrimaryImageAspectRatio,BasicSyncInfo,UserData,"
          "SeriesId";
  if (!include_types.empty()) {
    path << "&IncludeItemTypes=" << include_types;
  }
  auto [json, err] = request("GET", path.str());
  if (err) {
    return {std::nullopt, err};
  }
  return {parse_items(*json), std::nullopt};
}

std::pair<std::optional<std::vector<MediaItem>>, std::optional<ClientError>>
Client::search(const std::string& query, int limit) {
  CURL* curl = curl_easy_init();
  std::string q = curl ? url_encode(curl, query) : query;
  if (curl) {
    curl_easy_cleanup(curl);
  }
  std::string uid;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    uid = user_id_;
  }
  std::ostringstream path;
  path << "/Users/" << uid << "/Items?SearchTerm=" << q
       << "&IncludeItemTypes=Movie,Series,Episode,BoxSet&Recursive=true&Limit="
       << limit
       << "&Fields=Overview,PrimaryImageAspectRatio,BasicSyncInfo,UserData";
  auto [json, err] = request("GET", path.str());
  if (err) {
    return {std::nullopt, err};
  }
  return {parse_items(*json), std::nullopt};
}

std::pair<std::optional<MediaItem>, std::optional<ClientError>> Client::get_item(
    const std::string& item_id) {
  std::string uid;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    uid = user_id_;
  }
  auto [json, err] = request(
      "GET", "/Users/" + uid + "/Items/" + item_id +
                 "?Fields=Overview,PrimaryImageAspectRatio,MediaSources,UserData,"
                 "Chapters");
  if (err) {
    return {std::nullopt, err};
  }
  return {parse_item(*json), std::nullopt};
}

std::pair<std::optional<std::vector<MediaItem>>, std::optional<ClientError>>
Client::get_seasons(const std::string& series_id) {
  if (series_id.empty()) {
    return {std::nullopt, ClientError{"Series id is missing", 0}};
  }
  std::string uid;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    uid = user_id_;
  }
  auto [json, err] = request(
      "GET", "/Shows/" + series_id + "/Seasons?UserId=" + uid +
                 "&Fields=Overview,PrimaryImageAspectRatio,UserData,SeriesId");
  if (err) {
    return {std::nullopt, err};
  }
  auto items = parse_items(*json);
  for (auto& item : items) {
    if (item.series_id.empty()) {
      item.series_id = series_id;
    }
    if (item.type.empty()) {
      item.type = "Season";
    }
  }
  return {std::move(items), std::nullopt};
}

std::pair<std::optional<std::vector<MediaItem>>, std::optional<ClientError>>
Client::get_episodes(const std::string& series_id,
                     const std::string& season_id) {
  if (season_id.empty()) {
    return {std::nullopt, ClientError{"Season id is missing", 0}};
  }
  // Prefer listing the season's children — does not require SeriesId (often
  // omitted on season DTOs) and avoids /Shows//{id} malformed paths.
  if (series_id.empty()) {
    return get_items(season_id, "Episode", 0, 500);
  }
  std::string uid;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    uid = user_id_;
  }
  std::ostringstream path;
  path << "/Shows/" << series_id << "/Episodes?UserId=" << uid
       << "&SeasonId=" << season_id
       << "&Fields=Overview,PrimaryImageAspectRatio,UserData,SeriesId";
  auto [json, err] = request("GET", path.str());
  if (err) {
    // Fallback if the Shows/Episodes route rejects the request.
    return get_items(season_id, "Episode", 0, 500);
  }
  auto items = parse_items(*json);
  for (auto& item : items) {
    if (item.series_id.empty()) {
      item.series_id = series_id;
    }
    if (item.season_id.empty()) {
      item.season_id = season_id;
    }
  }
  return {std::move(items), std::nullopt};
}

std::pair<std::optional<PlaybackInfo>, std::optional<ClientError>>
Client::get_playback_info(const std::string& item_id, int64_t start_ticks,
                          int max_bitrate_bps) {
  std::string uid;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    uid = user_id_;
  }
  const int cap = jf::effective_max_streaming_bitrate(max_bitrate_bps);
  const bool auto_quality = max_bitrate_bps <= 0;
  nlohmann::json body = {
      {"DeviceProfile", device_profile_for_bitrate(max_bitrate_bps)},
      {"StartTimeTicks", start_ticks},
      {"MaxStreamingBitrate", cap},
      // Auto: allow Direct Play. Capped quality: prefer transcode/stream under
      // the bitrate budget (server may still DirectStream when under limit).
      {"EnableDirectPlay", auto_quality},
      {"EnableDirectStream", true},
      {"EnableTranscoding", true},
      {"AllowVideoStreamCopy", auto_quality},
      {"AllowAudioStreamCopy", true},
      {"AutoOpenLiveStream", false},
  };
  const std::string path =
      "/Items/" + item_id + "/PlaybackInfo?UserId=" + uid;
  auto [json, err] = request("POST", path, body.dump());
  if (err) {
    return {std::nullopt, err};
  }
  return {parse_playback_info(*json), std::nullopt};
}

std::optional<ClientError> Client::report_playing(
    const std::string& item_id, const std::string& media_source_id,
    const std::string& play_session_id, int64_t position_ticks, bool can_seek) {
  nlohmann::json body = {
      {"ItemId", item_id},
      {"MediaSourceId", media_source_id},
      {"PlaySessionId", play_session_id},
      {"PositionTicks", position_ticks},
      {"CanSeek", can_seek},
      {"IsPaused", false},
      {"PlayMethod", "DirectStream"},
  };
  auto [json, err] =
      request("POST", "/Sessions/Playing", body.dump(), true,
              jf::constants::kSessionReportTimeoutSec);
  if (err) {
    JF_LOG_WARN("http", "session_playing_failed", "item_id", item_id, "err",
                err->message);
  }
  return err;
}

std::optional<ClientError> Client::report_progress(
    const std::string& item_id, const std::string& media_source_id,
    const std::string& play_session_id, int64_t position_ticks, bool is_paused) {
  nlohmann::json body = {
      {"ItemId", item_id},
      {"MediaSourceId", media_source_id},
      {"PlaySessionId", play_session_id},
      {"PositionTicks", position_ticks},
      {"IsPaused", is_paused},
      {"CanSeek", true},
      {"PlayMethod", "DirectStream"},
  };
  auto [json, err] =
      request("POST", "/Sessions/Playing/Progress", body.dump(), true,
              jf::constants::kSessionReportTimeoutSec);
  if (err) {
    JF_LOG_WARN("http", "session_progress_failed", "item_id", item_id, "err",
                err->message);
  }
  return err;
}

std::optional<ClientError> Client::report_stopped(
    const std::string& item_id, const std::string& media_source_id,
    const std::string& play_session_id, int64_t position_ticks) {
  nlohmann::json body = {
      {"ItemId", item_id},
      {"MediaSourceId", media_source_id},
      {"PlaySessionId", play_session_id},
      {"PositionTicks", position_ticks},
  };
  auto [json, err] =
      request("POST", "/Sessions/Playing/Stopped", body.dump(), true,
              jf::constants::kSessionReportTimeoutSec);
  if (err) {
    JF_LOG_WARN("http", "session_stopped_failed", "item_id", item_id, "err",
                err->message);
  }
  return err;
}

std::string Client::image_url(const std::string& item_id, int max_width) const {
  std::lock_guard<std::mutex> lock(mutex_);
  if (base_url_.empty() || item_id.empty()) {
    return {};
  }
  std::ostringstream oss;
  oss << base_url_ << "/Items/" << item_id << "/Images/Primary?maxWidth="
      << max_width << "&quality=90";
  if (!token_.empty()) {
    oss << "&api_key=" << token_;
  }
  return oss.str();
}

std::string Client::resolve_stream_url(const std::string& item_id,
                                       const PlaybackInfo& info) const {
  if (info.media_sources.empty() || item_id.empty()) {
    return {};
  }
  const auto& src = info.media_sources.front();

  std::string relative;
  // Prefer direct play/stream over transcoding when the server provides a URL.
  if (!src.direct_stream_url.empty()) {
    relative = src.direct_stream_url;
  } else if (!src.transcoding_url.empty()) {
    relative = src.transcoding_url;
  }

  std::lock_guard<std::mutex> lock(mutex_);
  auto with_api_key = [this](std::string url) {
    if (token_.empty()) {
      return url;
    }
    if (url.find("api_key=") != std::string::npos) {
      return url;
    }
    url += (url.find('?') == std::string::npos) ? "?" : "&";
    url += "api_key=" + token_;
    return url;
  };

  if (relative.empty()) {
    // Jellyfin omits DirectStreamUrl when SupportsDirectPlay is true; build a
    // static stream URL that mpv can open with api_key (not Authorization —
    // MediaBrowser headers contain commas and break mpv http-header-fields).
    if (src.supports_direct_play || src.supports_direct_stream) {
      std::ostringstream oss;
      oss << base_url_ << "/Videos/" << item_id
          << "/stream?static=true&mediaSourceId=" << src.id;
      return with_api_key(oss.str());
    }
    return {};
  }

  std::string url;
  if (relative.rfind("http://", 0) == 0 || relative.rfind("https://", 0) == 0) {
    url = std::move(relative);
  } else if (!relative.empty() && relative.front() != '/') {
    url = base_url_ + "/" + relative;
  } else {
    url = base_url_ + relative;
  }
  return with_api_key(std::move(url));
}

std::string Client::subtitle_stream_url(const std::string& item_id,
                                        const std::string& media_source_id,
                                        const MediaStream& stream) const {
  if (item_id.empty() || media_source_id.empty() || stream.index < 0) {
    return {};
  }
  std::lock_guard<std::mutex> lock(mutex_);
  auto with_api_key = [this](std::string url) {
    if (token_.empty()) {
      return url;
    }
    if (url.find("api_key=") != std::string::npos) {
      return url;
    }
    url += (url.find('?') == std::string::npos) ? "?" : "&";
    url += "api_key=" + token_;
    return url;
  };

  if (!stream.delivery_url.empty()) {
    std::string url = stream.delivery_url;
    if (url.rfind("http://", 0) != 0 && url.rfind("https://", 0) != 0) {
      if (!url.empty() && url.front() != '/') {
        url = base_url_ + "/" + url;
      } else {
        url = base_url_ + url;
      }
    }
    return with_api_key(std::move(url));
  }

  // Prefer vtt for broad mpv support; Jellyfin converts from other formats.
  std::string format = "vtt";
  std::string codec = stream.codec;
  for (char& c : codec) {
    c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  }
  if (codec == "ass" || codec == "ssa") {
    format = codec;
  } else if (codec == "subrip" || codec == "srt") {
    format = "srt";
  }

  std::ostringstream oss;
  oss << base_url_ << "/Videos/" << item_id << "/" << media_source_id
      << "/Subtitles/" << stream.index << "/Stream." << format;
  return with_api_key(oss.str());
}

}  // namespace jf::api
