/**
 * @file playback_bar.hpp
 * @brief Player chrome: title, seek bar, time labels, play/pause, volume.
 */
#pragma once

#include <functional>
#include <string>

#include <gtkmm.h>

namespace jf {

class PlaybackBar : public Gtk::Box {
 public:
  using Action = std::function<void()>;
  using SeekAction = std::function<void(double fraction)>;
  using VolumeAction = std::function<void(int volume)>;
  using MuteAction = std::function<void(bool muted)>;

  PlaybackBar(Action on_play_pause, SeekAction on_seek);

  void set_title(const std::string& title);
  void set_playing(bool playing);
  void set_time(double pos, double duration);
  /** Clear title/time/seek/playing — used when leaving or switching titles.
   *  Volume is a preference and is left as is. */
  void reset();

  /** Called while the volume slider moves (0–100). */
  void set_volume_handler(VolumeAction handler);
  /** Called when the speaker button is clicked, with the requested state. */
  void set_mute_handler(MuteAction handler);
  /** Show volume / mute without invoking the handlers. */
  void set_volume(int volume, bool muted);
  int volume() const;
  bool muted() const { return muted_; }

 private:
  void apply_play_pause_icon();
  void apply_styles();
  void apply_volume_icon();

  Action on_play_pause_;
  SeekAction on_seek_;

  Gtk::Label title_label_;
  Gtk::Scale seek_scale_;
  Gtk::Label position_label_;
  Gtk::Label duration_label_;
  Gtk::Button play_pause_btn_;
  Gtk::Button mute_btn_;
  Gtk::Scale volume_scale_;

  VolumeAction on_volume_;
  MuteAction on_mute_;
  bool muted_ = false;
  sigc::connection volume_conn_;

  bool playing_ = false;
  bool seeking_ = false;
  sigc::connection seek_conn_;
};

}  // namespace jf
