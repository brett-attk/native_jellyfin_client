#include "infra/mpv_player.hpp"

#include "infra/constants.hpp"
#include "infra/logging.hpp"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <future>
#include <stdexcept>

#include <mpv/client.h>

namespace jf {
namespace {

void set_option_string(mpv_handle* mpv, const char* name, const char* value) {
  mpv_set_option_string(mpv, name, value);
}

void set_property_string(mpv_handle* mpv, const char* name, const char* value) {
  mpv_set_property_string(mpv, name, value);
}

}  // namespace

MpvPlayer::MpvPlayer(bool osc_enabled) {
  osc_enabled_.store(osc_enabled);
  worker_ = std::thread([this] { run_worker(); });
}

MpvPlayer::~MpvPlayer() { shutdown(); }

void MpvPlayer::run_worker() {
  // Single thread owns all mpv_* calls: drain jobs, then pump events.
  while (true) {
    std::optional<Job> job;
    bool have_job = false;
    {
      std::unique_lock<std::mutex> lock(jobs_mutex_);
      if (!jobs_.empty()) {
        job = std::move(jobs_.front());
        jobs_.pop();
        have_job = true;
      }
    }
    if (have_job) {
      if (!job) {
        break;  // shutdown sentinel (nullopt)
      }
      try {
        (*job)();
      } catch (const std::exception& exc) {
        JF_LOG_ERROR("player", "worker_job_failed", "err", exc.what());
      } catch (...) {
        JF_LOG_ERROR("player", "worker_job_failed", "err", "unknown");
      }
      continue;
    }

    mpv_handle* mpv = nullptr;
    {
      std::lock_guard<std::mutex> lock(lock_);
      mpv = player_;
    }
    if (mpv && !events_stop_.load()) {
      mpv_event* event = mpv_wait_event(mpv, 0.05);
      if (event && event->event_id != MPV_EVENT_NONE) {
        dispatch_event(mpv, event);
      }
    } else {
      std::unique_lock<std::mutex> lock(jobs_mutex_);
      jobs_cv_.wait_for(lock, std::chrono::milliseconds(50), [&] {
        return !jobs_.empty() || stopping_.load();
      });
      if (stopping_.load() && jobs_.empty()) {
        break;
      }
    }
  }
}

void MpvPlayer::submit(Job job) {
  {
    std::lock_guard<std::mutex> lock(jobs_mutex_);
    if (stopping_) {
      return;
    }
    jobs_.push(std::move(job));
  }
  jobs_cv_.notify_one();
}

void MpvPlayer::attach(int64_t wid) {
  {
    std::lock_guard<std::mutex> lock(lock_);
    if (player_ != nullptr || stopping_) {
      return;
    }
    // LC_NUMERIC=C is set once at process start (main.cpp).
    mpv_handle* mpv = mpv_create();
    if (!mpv) {
      throw std::runtime_error("mpv_create failed");
    }

    const std::string wid_str = std::to_string(wid);
    set_option_string(mpv, "wid", wid_str.c_str());
    set_option_string(mpv, "vo", "x11");
    set_option_string(mpv, "force-window", "no");
    set_option_string(mpv, "idle", "yes");
    set_option_string(mpv, "input-default-bindings", "yes");
    set_option_string(mpv, "input-vo-keyboard", "yes");
    set_option_string(mpv, "osc", osc_enabled_.load() ? "yes" : "no");
    // Default visible; UI toggles cursor-autohide=always/no for FS idle hide.
    // fs-only is off — with wid embedding mpv's own fullscreen flag is unreliable.
    set_option_string(mpv, "cursor-autohide", "no");
    set_option_string(mpv, "cursor-autohide-fs-only", "no");
    set_option_string(mpv, "keepaspect", "yes");
    set_option_string(mpv, "keepaspect-window", "no");
    set_option_string(mpv, "panscan", "0");
    set_option_string(mpv, "video-unscaled", "no");
    set_option_string(mpv, "video-zoom", "0");
    set_option_string(mpv, "video-pan-x", "0");
    set_option_string(mpv, "video-pan-y", "0");
    set_option_string(mpv, "video-align-x", "0");
    set_option_string(mpv, "video-align-y", "0");
    set_option_string(mpv, "cache", "yes");
    set_option_string(mpv, "demuxer-max-bytes", "64MiB");
    set_option_string(mpv, "demuxer-readahead-secs", "20");
    set_option_string(mpv, "volume", std::to_string(volume_.load()).c_str());

    if (mpv_initialize(mpv) < 0) {
      mpv_terminate_destroy(mpv);
      throw std::runtime_error("mpv_initialize failed");
    }

    // mpv's own warnings/errors (e.g. stream open failures) go to our log;
    // their text often contains stream URLs, which log_write redacts.
    mpv_request_log_messages(mpv, "warn");
    JF_LOG_INFO("player", "mpv_initialized", "wid",
                static_cast<unsigned long long>(wid));
    mpv_observe_property(mpv, 0, "fullscreen", MPV_FORMAT_FLAG);
    mpv_observe_property(mpv, 0, "time-pos", MPV_FORMAT_DOUBLE);
    mpv_observe_property(mpv, 0, "duration", MPV_FORMAT_DOUBLE);
    mpv_observe_property(mpv, 0, "pause", MPV_FORMAT_FLAG);
    mpv_observe_property(mpv, 0, "track-list", MPV_FORMAT_NODE);
    player_ = mpv;
    events_stop_ = false;
  }
  jobs_cv_.notify_one();
  submit([this] { apply_audio_state(); });
  submit([this] { apply_osc(); });
  submit([this] { apply_headers(); });
  submit([this] { apply_video_fit(); });
}

void MpvPlayer::dispatch_event(mpv_handle* mpv, mpv_event* event) {
  if (!mpv || !event) {
    return;
  }
  if (event->event_id == MPV_EVENT_SHUTDOWN) {
    JF_LOG_INFO("player", "mpv_shutdown");
    events_stop_ = true;
    return;
  }
  if (event->event_id == MPV_EVENT_LOG_MESSAGE) {
    auto* msg = static_cast<mpv_event_log_message*>(event->data);
    if (msg && msg->text) {
      std::string text = msg->text;
      while (!text.empty() && (text.back() == '\n' || text.back() == '\r')) {
        text.pop_back();
      }
      const char* prefix = msg->prefix ? msg->prefix : "";
      if (msg->log_level <= MPV_LOG_LEVEL_ERROR) {
        JF_LOG_ERROR("mpv", "log", "module", prefix, "level",
                     msg->level ? msg->level : "", "msg", text);
      } else {
        JF_LOG_WARN("mpv", "log", "module", prefix, "level",
                    msg->level ? msg->level : "", "msg", text);
      }
    }
    return;
  }
  if (event->event_id == MPV_EVENT_START_FILE) {
    JF_LOG_INFO("player", "start_file");
    return;
  }
  if (event->event_id == MPV_EVENT_FILE_LOADED) {
    JF_LOG_INFO("player", "file_loaded");
    double pending = 0.0;
    TracksHandler tracks_handler;
    {
      std::lock_guard<std::mutex> lock(lock_);
      pending = pending_start_seconds_;
      pending_start_seconds_ = 0.0;
      tracks_handler = on_tracks_;
    }
    if (pending > 0.5) {
      // Demuxer is ready now; seeking right after loadfile (before this event)
      // races and restarts at 0.
      if (mpv_set_property(mpv, "time-pos", MPV_FORMAT_DOUBLE, &pending) < 0) {
        const std::string pos = std::to_string(pending);
        const char* seek_args[] = {"seek", pos.c_str(), "absolute", nullptr};
        if (mpv_command(mpv, seek_args) < 0) {
          JF_LOG_ERROR("player", "resume_seek_failed", "pos_s", pos);
        } else {
          JF_LOG_INFO("player", "resume_seek_applied", "pos_s", pos,
                      "via", "command");
        }
      } else {
        JF_LOG_INFO("player", "resume_seek_applied", "pos_s", pending,
                    "via", "property");
      }
    }
    if (tracks_handler) {
      tracks_handler(read_tracks(mpv));
    }
    return;
  }
  if (event->event_id == MPV_EVENT_END_FILE) {
    auto* end = static_cast<mpv_event_end_file*>(event->data);
    if (end) {
      const char* reason = "unknown";
      switch (end->reason) {
        case MPV_END_FILE_REASON_EOF:
          reason = "eof";
          break;
        case MPV_END_FILE_REASON_STOP:
          reason = "stop";
          break;
        case MPV_END_FILE_REASON_QUIT:
          reason = "quit";
          break;
        case MPV_END_FILE_REASON_ERROR:
          reason = "error";
          break;
        case MPV_END_FILE_REASON_REDIRECT:
          reason = "redirect";
          break;
      }
      if (end->reason == MPV_END_FILE_REASON_ERROR) {
        JF_LOG_ERROR("player", "end_file_error", "err",
                     mpv_error_string(end->error), "code", end->error);
      } else {
        JF_LOG_INFO("player", "end_file", "reason", reason);
      }
    }
    if (end && end->reason == MPV_END_FILE_REASON_EOF) {
      EndHandler handler;
      {
        std::lock_guard<std::mutex> lock(lock_);
        handler = on_end_;
      }
      if (handler) {
        handler();
      }
    }
    return;
  }
  if (event->event_id != MPV_EVENT_PROPERTY_CHANGE) {
    return;
  }
  auto* prop = static_cast<mpv_event_property*>(event->data);
  if (!prop || !prop->name) {
    return;
  }
  if (std::strcmp(prop->name, "fullscreen") == 0 &&
      prop->format == MPV_FORMAT_FLAG && prop->data) {
    const bool enabled = *static_cast<int*>(prop->data) != 0;
    fullscreen_.store(enabled);
    FullscreenHandler handler;
    {
      std::lock_guard<std::mutex> lock(lock_);
      handler = on_fullscreen_;
    }
    if (handler) {
      handler(enabled);
    }
  } else if (std::strcmp(prop->name, "time-pos") == 0 &&
             prop->format == MPV_FORMAT_DOUBLE && prop->data) {
    const double pos = *static_cast<double*>(prop->data);
    time_pos_.store(pos);
    TimeHandler handler;
    const double dur = duration_.load();
    {
      std::lock_guard<std::mutex> lock(lock_);
      handler = on_time_;
    }
    if (handler) {
      handler(pos, dur);
    }
  } else if (std::strcmp(prop->name, "duration") == 0 &&
             prop->format == MPV_FORMAT_DOUBLE && prop->data) {
    duration_.store(*static_cast<double*>(prop->data));
  } else if (std::strcmp(prop->name, "pause") == 0 &&
             prop->format == MPV_FORMAT_FLAG && prop->data) {
    const bool paused = *static_cast<int*>(prop->data) != 0;
    paused_.store(paused);
    PauseHandler handler;
    {
      std::lock_guard<std::mutex> lock(lock_);
      handler = on_pause_;
    }
    if (handler) {
      handler(paused);
    }
  } else if (std::strcmp(prop->name, "track-list") == 0) {
    TracksHandler handler;
    {
      std::lock_guard<std::mutex> lock(lock_);
      handler = on_tracks_;
    }
    if (handler) {
      handler(read_tracks(mpv));
    }
  }
}

void MpvPlayer::set_fullscreen_handler(FullscreenHandler handler) {
  std::lock_guard<std::mutex> lock(lock_);
  on_fullscreen_ = std::move(handler);
}

void MpvPlayer::set_time_handler(TimeHandler handler) {
  std::lock_guard<std::mutex> lock(lock_);
  on_time_ = std::move(handler);
}

void MpvPlayer::set_pause_handler(PauseHandler handler) {
  std::lock_guard<std::mutex> lock(lock_);
  on_pause_ = std::move(handler);
}

void MpvPlayer::set_end_handler(EndHandler handler) {
  std::lock_guard<std::mutex> lock(lock_);
  on_end_ = std::move(handler);
}

void MpvPlayer::set_tracks_handler(TracksHandler handler) {
  std::lock_guard<std::mutex> lock(lock_);
  on_tracks_ = std::move(handler);
}

void MpvPlayer::set_http_headers(const std::vector<std::string>& headers) {
  {
    std::lock_guard<std::mutex> lock(lock_);
    http_headers_ = headers;
  }
  submit([this] { apply_headers(); });
}

void MpvPlayer::apply_headers() {
  mpv_handle* player = nullptr;
  std::vector<std::string> headers;
  {
    std::lock_guard<std::mutex> lock(lock_);
    player = player_;
    headers = http_headers_;
  }
  if (!player) {
    return;
  }
  if (headers.empty()) {
    set_property_string(player, "http-header-fields", "");
    return;
  }
  // Use newlines — commas appear inside MediaBrowser Authorization values and
  // would split a single header into invalid fragments if used as separator.
  std::string joined;
  for (size_t i = 0; i < headers.size(); ++i) {
    if (i) {
      joined += '\n';
    }
    joined += headers[i];
  }
  set_property_string(player, "http-header-fields", joined.c_str());
}

void MpvPlayer::play(const std::string& url, double start_seconds) {
  if (url.empty()) {
    JF_LOG_ERROR("player", "play_empty_url");
    return;
  }
  int gen = 0;
  {
    std::lock_guard<std::mutex> lock(lock_);
    media_url_ = url;
    start_seconds_ = start_seconds;
    paused_ = false;
    ++media_gen_;
    gen = media_gen_;
  }
  submit([this, gen] { apply_media(gen); });
}

void MpvPlayer::stop() {
  int gen = 0;
  {
    std::lock_guard<std::mutex> lock(lock_);
    media_url_.reset();
    start_seconds_ = 0.0;
    pending_start_seconds_ = 0.0;
    ++media_gen_;
    gen = media_gen_;
  }
  // Drop cached clock immediately so UI/session code cannot read the prior
  // title's position while stop is in flight on the worker thread.
  time_pos_.store(0.0);
  duration_.store(0.0);
  paused_.store(false);
  submit([this, gen] { apply_media(gen); });
}

void MpvPlayer::apply_media(int gen) {
  std::optional<std::string> url;
  double start = 0.0;
  mpv_handle* player = nullptr;
  {
    std::lock_guard<std::mutex> lock(lock_);
    if (gen != media_gen_) {
      return;
    }
    url = media_url_;
    start = start_seconds_;
    pending_start_seconds_ = (url && start > 0.5) ? start : 0.0;
    player = player_;
  }
  if (!player) {
    return;
  }
  if (url) {
    // Do NOT pass loadfile option start= — with Jellyfin HTTP/stream URLs
    // mpv rejects it (loadfile fails) and resume never starts. Seek after
    // FILE_LOADED via pending_start_seconds_ instead.
    if (start > 0.5) {
      JF_LOG_INFO("player", "resume_seek_pending", "pos_s", start);
    }
    JF_LOG_INFO("player", "loadfile", "start_s", start);
    const char* args[] = {"loadfile", url->c_str(), "replace", nullptr};
    if (mpv_command(player, args) < 0) {
      JF_LOG_ERROR("player", "loadfile_failed");
    }
    int pause_flag = 0;
    mpv_set_property(player, "pause", MPV_FORMAT_FLAG, &pause_flag);
    apply_video_fit();
  } else {
    {
      std::lock_guard<std::mutex> lock(lock_);
      pending_start_seconds_ = 0.0;
    }
    JF_LOG_INFO("player", "stop");
    const char* args[] = {"stop", nullptr};
    if (mpv_command(player, args) < 0) {
      JF_LOG_ERROR("player", "stop_failed");
    }
  }
}

void MpvPlayer::pause(bool paused) {
  paused_.store(paused);
  submit([this, paused] {
    mpv_handle* player = nullptr;
    {
      std::lock_guard<std::mutex> lock(lock_);
      player = player_;
    }
    if (!player) {
      return;
    }
    int flag = paused ? 1 : 0;
    mpv_set_property(player, "pause", MPV_FORMAT_FLAG, &flag);
  });
}

bool MpvPlayer::toggle_pause() {
  const bool next = !paused_.load();
  pause(next);
  return next;
}

void MpvPlayer::seek(double seconds, bool absolute) {
  submit([this, seconds, absolute] {
    mpv_handle* player = nullptr;
    {
      std::lock_guard<std::mutex> lock(lock_);
      player = player_;
    }
    if (!player) {
      return;
    }
    std::string amount = std::to_string(seconds);
    const char* mode = absolute ? "absolute" : "relative";
    const char* args[] = {"seek", amount.c_str(), mode, nullptr};
    mpv_command_async(player, 0, args);
  });
}

void MpvPlayer::set_volume(int volume) {
  volume_.store(std::clamp(volume, 0, 100));
  submit([this] { apply_audio_state(); });
}

int MpvPlayer::volume_up(int step) {
  set_volume(volume_.load() + step);
  return volume_.load();
}

int MpvPlayer::volume_down(int step) {
  set_volume(volume_.load() - step);
  return volume_.load();
}

bool MpvPlayer::set_mute(bool muted) {
  muted_.store(muted);
  submit([this] { apply_audio_state(); });
  return muted_.load();
}

bool MpvPlayer::mute_toggle() { return set_mute(!muted_.load()); }

void MpvPlayer::apply_audio_state() {
  mpv_handle* player = nullptr;
  {
    std::lock_guard<std::mutex> lock(lock_);
    player = player_;
  }
  if (!player) {
    return;
  }
  double vol = volume_.load();
  mpv_set_property(player, "volume", MPV_FORMAT_DOUBLE, &vol);
  int mute = muted_.load() ? 1 : 0;
  mpv_set_property(player, "mute", MPV_FORMAT_FLAG, &mute);
}

bool MpvPlayer::set_osc_enabled(bool enabled) {
  osc_enabled_.store(enabled);
  submit([this] { apply_osc(); });
  return osc_enabled_.load();
}

void MpvPlayer::apply_osc() {
  mpv_handle* player = nullptr;
  bool osc_enabled = false;
  {
    std::lock_guard<std::mutex> lock(lock_);
    player = player_;
    osc_enabled = osc_enabled_.load();
  }
  if (!player) {
    return;
  }
  set_property_string(player, "osc", osc_enabled ? "yes" : "no");
  if (osc_enabled) {
    const char* args[] = {"script-message", "osc-visibility", "auto", "no-osd",
                          nullptr};
    mpv_command(player, args);
  } else {
    const char* args[] = {"script-message", "osc-visibility", "never", "no-osd",
                          nullptr};
    mpv_command(player, args);
  }
}

void MpvPlayer::apply_video_fit() {
  mpv_handle* player = nullptr;
  {
    std::lock_guard<std::mutex> lock(lock_);
    player = player_;
  }
  if (!player) {
    return;
  }
  // Largest scale that fits the current window; never crop edges.
  set_property_string(player, "keepaspect", "yes");
  set_property_string(player, "keepaspect-window", "no");
  double panscan = 0.0;
  double zoom = 0.0;
  double zero = 0.0;
  mpv_set_property(player, "panscan", MPV_FORMAT_DOUBLE, &panscan);
  mpv_set_property(player, "video-zoom", MPV_FORMAT_DOUBLE, &zoom);
  mpv_set_property(player, "video-pan-x", MPV_FORMAT_DOUBLE, &zero);
  mpv_set_property(player, "video-pan-y", MPV_FORMAT_DOUBLE, &zero);
  mpv_set_property(player, "video-align-x", MPV_FORMAT_DOUBLE, &zero);
  mpv_set_property(player, "video-align-y", MPV_FORMAT_DOUBLE, &zero);
  set_property_string(player, "video-unscaled", "no");
}

void MpvPlayer::notify_resize() {
  submit([this] { apply_video_fit(); });
}

void MpvPlayer::set_fullscreen(bool enabled) {
  fullscreen_.store(enabled);
  submit([this, enabled] { apply_fullscreen(enabled); });
}

void MpvPlayer::apply_fullscreen(bool enabled) {
  mpv_handle* player = nullptr;
  {
    std::lock_guard<std::mutex> lock(lock_);
    player = player_;
  }
  if (!player) {
    return;
  }
  int flag = enabled ? 1 : 0;
  mpv_set_property(player, "fullscreen", MPV_FORMAT_FLAG, &flag);
}

bool MpvPlayer::toggle_fullscreen() {
  const bool next = !fullscreen_.load();
  set_fullscreen(next);
  return next;
}

void MpvPlayer::set_cursor_hidden(bool hidden) {
  submit([this, hidden] {
    mpv_handle* player = nullptr;
    {
      std::lock_guard<std::mutex> lock(lock_);
      player = player_;
    }
    if (!player) {
      return;
    }
    set_property_string(player, "cursor-autohide", hidden ? "always" : "no");
  });
}

void MpvPlayer::set_aid(int id) {
  submit([this, id] {
    mpv_handle* player = nullptr;
    {
      std::lock_guard<std::mutex> lock(lock_);
      player = player_;
    }
    if (!player) {
      return;
    }
    int64_t aid = id;
    mpv_set_property(player, "aid", MPV_FORMAT_INT64, &aid);
  });
}

void MpvPlayer::set_sid(int id) {
  submit([this, id] {
    mpv_handle* player = nullptr;
    {
      std::lock_guard<std::mutex> lock(lock_);
      player = player_;
    }
    if (!player) {
      return;
    }
    if (id <= 0) {
      set_property_string(player, "sid", "no");
    } else {
      int64_t sid = id;
      mpv_set_property(player, "sid", MPV_FORMAT_INT64, &sid);
    }
  });
}

void MpvPlayer::add_subtitle(const std::string& url, const std::string& title,
                             bool select) {
  if (url.empty()) {
    return;
  }
  submit([this, url, title, select] {
    mpv_handle* player = nullptr;
    {
      std::lock_guard<std::mutex> lock(lock_);
      player = player_;
    }
    if (!player) {
      return;
    }
    // flags: select | auto | cached
    const char* flag = select ? "select" : "auto";
    const char* title_c = title.empty() ? "subtitle" : title.c_str();
    const char* args[] = {"sub-add", url.c_str(), flag, title_c, nullptr};
    if (mpv_command(player, args) < 0) {
      // Never log the URL itself: it carries api_key.
      JF_LOG_ERROR("player", "sub_add_failed", "title", title);
    }
  });
}

std::vector<MediaTrack> MpvPlayer::read_tracks(mpv_handle* mpv) {
  std::vector<MediaTrack> out;
  mpv_node node{};
  if (mpv_get_property(mpv, "track-list", MPV_FORMAT_NODE, &node) < 0) {
    return out;
  }
  if (node.format != MPV_FORMAT_NODE_ARRAY || !node.u.list) {
    mpv_free_node_contents(&node);
    return out;
  }
  for (int i = 0; i < node.u.list->num; ++i) {
    mpv_node& entry = node.u.list->values[i];
    if (entry.format != MPV_FORMAT_NODE_MAP || !entry.u.list) {
      continue;
    }
    MediaTrack track;
    for (int j = 0; j < entry.u.list->num; ++j) {
      const char* key = entry.u.list->keys[j];
      mpv_node& val = entry.u.list->values[j];
      if (!key) {
        continue;
      }
      if (std::strcmp(key, "id") == 0 && val.format == MPV_FORMAT_INT64) {
        track.id = static_cast<int>(val.u.int64);
      } else if (std::strcmp(key, "type") == 0 &&
                 val.format == MPV_FORMAT_STRING && val.u.string) {
        track.type = val.u.string;
      } else if (std::strcmp(key, "title") == 0 &&
                 val.format == MPV_FORMAT_STRING && val.u.string) {
        track.title = val.u.string;
      } else if (std::strcmp(key, "lang") == 0 &&
                 val.format == MPV_FORMAT_STRING && val.u.string) {
        track.lang = val.u.string;
      } else if (std::strcmp(key, "selected") == 0 &&
                 val.format == MPV_FORMAT_FLAG) {
        track.selected = val.u.flag != 0;
      }
    }
    if (track.type == "audio" || track.type == "sub") {
      out.push_back(std::move(track));
    }
  }
  mpv_free_node_contents(&node);
  return out;
}

void MpvPlayer::refresh_tracks() {
  submit([this] {
    mpv_handle* player = nullptr;
    TracksHandler handler;
    {
      std::lock_guard<std::mutex> lock(lock_);
      player = player_;
      handler = on_tracks_;
    }
    if (!player || !handler) {
      return;
    }
    handler(read_tracks(player));
  });
}

void MpvPlayer::shutdown() {
  if (stopping_.exchange(true)) {
    return;
  }
  {
    std::lock_guard<std::mutex> lock(lock_);
    media_url_.reset();
    ++media_gen_;
  }
  events_stop_ = true;

  auto handle_out = std::make_shared<mpv_handle*>(nullptr);
  auto quit_done = std::make_shared<std::promise<void>>();
  std::future<void> quit_future = quit_done->get_future();

  {
    std::lock_guard<std::mutex> lock(jobs_mutex_);
    // Quit + detach handle on the worker (only thread that may call mpv_*).
    jobs_.push([this, handle_out, quit_done] {
      {
        std::lock_guard<std::mutex> guard(lock_);
        *handle_out = player_;
        player_ = nullptr;
      }
      if (*handle_out) {
        const char* args[] = {"quit", nullptr};
        mpv_command(*handle_out, args);
      }
      try {
        quit_done->set_value();
      } catch (...) {
      }
    });
    jobs_.push(std::nullopt);
  }
  jobs_cv_.notify_all();

  if (quit_future.wait_for(std::chrono::milliseconds(
          constants::kMpvQuitTimeoutMs)) == std::future_status::timeout) {
    JF_LOG_WARN("player", "quit_timeout");
  }

  if (worker_.joinable()) {
    worker_.join();
  }

  if (*handle_out) {
    mpv_terminate_destroy(*handle_out);
    *handle_out = nullptr;
  } else {
    mpv_handle* leftover = nullptr;
    {
      std::lock_guard<std::mutex> lock(lock_);
      leftover = player_;
      player_ = nullptr;
    }
    if (leftover) {
      mpv_terminate_destroy(leftover);
    }
  }
}

}  // namespace jf
