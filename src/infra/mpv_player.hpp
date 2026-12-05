/**
 * @file mpv_player.hpp
 * @brief libmpv playback wrapper with a single worker thread for all API calls.
 *
 * The video surface is an X11 window id from the GTK EventBox. Prefer
 * GDK_BACKEND=x11 so embedding works under Wayland compositors.
 */
#pragma once

#include <atomic>
#include <condition_variable>
#include <functional>
#include <mutex>
#include <optional>
#include <queue>
#include <string>
#include <thread>
#include <vector>

struct mpv_handle;
struct mpv_event;

namespace jf {

/** One audio or subtitle track reported by mpv. */
struct MediaTrack {
  int id = 0;
  std::string type;  // audio, sub
  std::string title;
  std::string lang;
  bool selected = false;
};

/**
 * libmpv wrapper. All mpv_* API calls run on a single worker thread
 * (commands + event pump) to avoid multi-thread client API races.
 */
class MpvPlayer {
 public:
  using FullscreenHandler = std::function<void(bool)>;
  using TimeHandler = std::function<void(double pos, double duration)>;
  using PauseHandler = std::function<void(bool paused)>;
  using EndHandler = std::function<void()>;
  using TracksHandler = std::function<void(std::vector<MediaTrack>)>;

  explicit MpvPlayer(bool osc_enabled = false);
  ~MpvPlayer();

  MpvPlayer(const MpvPlayer&) = delete;
  MpvPlayer& operator=(const MpvPlayer&) = delete;

  bool ready() const {
    std::lock_guard<std::mutex> lock(lock_);
    return player_ != nullptr;
  }

  void attach(int64_t wid);
  void play(const std::string& url, double start_seconds = 0.0);
  void stop();
  void set_http_headers(const std::vector<std::string>& headers);

  void pause(bool paused);
  bool toggle_pause();
  bool paused() const { return paused_.load(); }

  void seek(double seconds, bool absolute = false);

  void set_volume(int volume);
  int volume_up(int step = 5);
  int volume_down(int step = 5);
  bool set_mute(bool muted);
  bool mute_toggle();

  bool set_osc_enabled(bool enabled);
  bool osc_enabled() const { return osc_enabled_.load(); }
  int volume() const { return volume_.load(); }
  bool muted() const { return muted_.load(); }

  void set_fullscreen(bool enabled);
  bool toggle_fullscreen();
  /** Force cursor always hidden (true) or visible (false). Used for FS idle. */
  void set_cursor_hidden(bool hidden);
  void set_fullscreen_handler(FullscreenHandler handler);
  void set_time_handler(TimeHandler handler);
  void set_pause_handler(PauseHandler handler);
  void set_end_handler(EndHandler handler);
  void set_tracks_handler(TracksHandler handler);

  void set_aid(int id);
  void set_sid(int id);  // 0 = disable
  void add_subtitle(const std::string& url, const std::string& title,
                    bool select);
  void refresh_tracks();
  void notify_resize();

  double time_pos() const { return time_pos_.load(); }
  double duration() const { return duration_.load(); }

  void shutdown();

 private:
  using Job = std::function<void()>;

  void run_worker();
  void submit(Job job);
  void dispatch_event(mpv_handle* mpv, mpv_event* event);
  void apply_media(int gen);
  void apply_audio_state();
  void apply_osc();
  void apply_video_fit();
  void apply_fullscreen(bool enabled);
  void apply_headers();
  std::vector<MediaTrack> read_tracks(mpv_handle* mpv);

  mpv_handle* player_ = nullptr;
  FullscreenHandler on_fullscreen_;
  TimeHandler on_time_;
  PauseHandler on_pause_;
  EndHandler on_end_;
  TracksHandler on_tracks_;

  std::atomic<int> volume_{80};
  std::atomic<bool> muted_{false};
  std::atomic<bool> fullscreen_{false};
  std::atomic<bool> osc_enabled_{false};
  std::atomic<bool> paused_{false};
  std::atomic<double> time_pos_{0.0};
  std::atomic<double> duration_{0.0};
  double start_seconds_ = 0.0;
  /** Applied on FILE_LOADED — seek right after loadfile is often ignored. */
  double pending_start_seconds_ = 0.0;

  mutable std::mutex lock_;
  std::optional<std::string> media_url_;
  std::vector<std::string> http_headers_;
  int media_gen_ = 0;

  std::mutex jobs_mutex_;
  std::condition_variable jobs_cv_;
  std::queue<std::optional<Job>> jobs_;
  std::thread worker_;
  std::atomic<bool> stopping_{false};
  std::atomic<bool> events_stop_{false};
};

}  // namespace jf
