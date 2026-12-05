/**
 * @file main_presenter.hpp
 * @brief MVP coordinator: auth, navigation, playback, and Jellyfin session reports.
 *
 * Background work uses run_async(); results return via Glib::signal_idle.
 * The destructor drains outstanding async work so Client is not used after free.
 */
#pragma once

#include "infra/mpv_player.hpp"
#include "infra/system_volume.hpp"
#include "jellyfin/client.hpp"
#include "jellyfin/models.hpp"
#include "model/settings.hpp"
#include "view/connect_dialog.hpp"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace jf {

class MainWindow;

class MainPresenter {
 public:
  explicit MainPresenter(MainWindow& window);
  ~MainPresenter();

  void show_connect();
  void disconnect();
  void show_home();
  void show_library_view(const api::MediaItem& view);
  void search(const std::string& query);

  void toggle_pause();
  void stop_playback();
  /** Nav "Now Playing": return to the loaded (paused) title. */
  void show_now_playing();
  /**
   * The player page was just left: pause the loaded title (kept for Now
   * Playing), cancel a title that is still loading, or reset the page if
   * nothing is loaded.
   */
  void on_player_left();
  void seek_fraction(double fraction);
  void volume_up();
  void volume_down();
  /** Player volume slider moved (0–100); saving is debounced. */
  void volume_changed(int volume);
  void mute_toggled(bool muted);
  void osc_toggled(bool enabled);
  void fullscreen_clicked();
  void select_audio(int id);
  /** Enable Jellyfin subtitle MediaStream by Index; -1 disables. */
  void select_subtitle_stream(int stream_index);
  void set_quality(int max_bitrate_bps);
  void show_quality_dialog();

 private:
  void on_video_realize();
  bool on_key_press(GdkEventKey* event);
  void try_restore_session();
  void connect_with(ConnectResult result);
  void on_authenticated(const std::string& username);
  void load_views();
  /**
   * Open an item on the detail page.
   * @param push_current  If true, push the current detail frame so Back returns
   *   here (Series→Season→Episode). If false, clear the detail stack (library
   *   entry).
   */
  void open_item(const api::MediaItem& item, bool push_current = false);
  void push_detail_frame();
  void navigate_back();
  /** Primary poster URL for library-style cards (empty if no ImageTags.Primary). */
  std::string library_image_url(const api::MediaItem& item) const;
  /** Ask resume vs start over when a saved position exists, then play. */
  void confirm_and_play(const api::MediaItem& item);
  void play_item(const api::MediaItem& item, bool resume);
  void load_jellyfin_subtitles();
  void apply_fullscreen_ui(bool enabled);

  /** Snapshot current playback position into playback_.item and return ticks. */
  int64_t capture_position_ticks();
  /** Queue Sessions/Playing (never on the UI thread). */
  void session_report_playing(int64_t position_ticks);
  /**
   * Queue Sessions/Playing/Progress.
   * @param force  Skip coalescing (pause/unpause).
   * When @p position_ticks is set, that value is reported (seek target);
   * otherwise the live player position is captured.
   */
  void session_report_progress(bool force = false,
                               std::optional<int64_t> position_ticks = std::nullopt);
  /** Queue Sessions/Playing/Stopped with the latest captured position. */
  void session_report_stopped(int64_t position_ticks);

  template <typename Fn>
  void run_async(Fn fn);

  MainWindow& window_;
  api::Client client_;
  MpvPlayer player_;
  AppSettings settings_;
  std::unique_ptr<ConnectDialog> connect_dialog_;
  std::shared_ptr<std::atomic<bool>> alive_;

  std::vector<api::MediaItem> views_;  // non-Live-TV libraries from /Views
  std::string last_page_ = "library";

  /** Detail drill-down stack (Series → Season → …). Back pops one frame. */
  struct DetailFrame {
    api::MediaItem item;
    std::vector<api::MediaItem> children;
    std::string children_heading;
  };
  std::vector<DetailFrame> detail_stack_;

  struct PlaybackState {
    api::MediaItem item;
    std::string media_source_id;
    std::string play_session_id;
    std::vector<api::MediaStream> media_streams;
    int selected_subtitle_index = -1;
    bool active = false;
    int64_t last_reported_ticks = -1;
    bool last_reported_paused = false;
  };
  PlaybackState playback_;
  /** play_item() is resolving the stream (page shown, nothing playing yet). */
  bool play_pending_ = false;
  /** Bumped on stop / new play so stale async + mpv callbacks are ignored. */
  std::atomic<std::uint64_t> playback_gen_{0};
  sigc::connection progress_conn_;
  sigc::connection resize_debounce_conn_;
  sigc::connection volume_save_conn_;
  /** Mirror the effective volume/mute into the player slider and the menu. */
  void sync_volume_ui();
  /** Apply a volume level from any control (slider, keys, menu). */
  void apply_volume(int volume);
  /** System sink changed (GTK thread). */
  void on_system_volume(int percent, bool muted);
  int current_volume() const;
  bool current_muted() const;

  /**
   * Volume follows the system output once libpulse reports the default sink
   * (use_system_volume_); until then, or without a sound server, mpv's own
   * volume is used and saved in settings.
   */
  SystemVolume system_volume_;
  bool use_system_volume_ = false;
  int system_percent_ = 0;
  bool system_muted_ = false;
  std::chrono::steady_clock::time_point last_local_volume_change_{};
  bool ui_fullscreen_ = false;

  std::mutex async_mutex_;
  std::condition_variable async_cv_;
  std::atomic<int> outstanding_async_{0};
  std::atomic<bool> time_ui_pending_{false};
  std::atomic<double> pending_time_pos_{0.0};
  std::atomic<double> pending_time_dur_{0.0};

  /**
   * Stop player + wipe UI/session state (title ended, switch titles,
   * disconnect). Also hides the Now Playing button.
   */
  void reset_player_session();
};

}  // namespace jf
