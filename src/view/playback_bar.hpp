/**
 * @file playback_bar.hpp
 * @brief Player chrome: title, seek bar, time labels, play/pause.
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

  PlaybackBar(Action on_play_pause, SeekAction on_seek);

  void set_title(const std::string& title);
  void set_playing(bool playing);
  void set_time(double pos, double duration);
  /** Clear title/time/seek/playing — used when leaving or switching titles. */
  void reset();

 private:
  void apply_play_pause_icon();
  void apply_styles();

  Action on_play_pause_;
  SeekAction on_seek_;

  Gtk::Label title_label_;
  Gtk::Scale seek_scale_;
  Gtk::Label position_label_;
  Gtk::Label duration_label_;
  Gtk::Button play_pause_btn_;

  bool playing_ = false;
  bool seeking_ = false;
  sigc::connection seek_conn_;
};

}  // namespace jf
