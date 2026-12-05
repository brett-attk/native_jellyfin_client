#include "view/playback_bar.hpp"

#include "infra/logging.hpp"
#include "infra/ui_debug.hpp"

#include <algorithm>
#include <cmath>
#include <iomanip>
#include <sstream>

namespace jf {
namespace {

std::string format_time(double seconds) {
  if (seconds < 0 || !std::isfinite(seconds)) {
    seconds = 0;
  }
  const int total = static_cast<int>(seconds);
  const int h = total / 3600;
  const int m = (total % 3600) / 60;
  const int s = total % 60;
  std::ostringstream oss;
  if (h > 0) {
    oss << h << ':' << std::setw(2) << std::setfill('0') << m << ':'
        << std::setw(2) << std::setfill('0') << s;
  } else {
    oss << m << ':' << std::setw(2) << std::setfill('0') << s;
  }
  return oss.str();
}

constexpr const char* kBarCss = R"(
.playback-bar {
  background-color: alpha(#0e0e10, 0.94);
  padding: 12px 20px 14px 20px;
  border-top: 1px solid alpha(#ffffff, 0.06);
}
.playback-bar .playback-title {
  font-size: 13px;
  font-weight: 600;
  letter-spacing: 0.02em;
  color: alpha(#ffffff, 0.92);
  margin-bottom: 2px;
}
.playback-bar .playback-time {
  font-size: 12px;
  font-feature-settings: "tnum";
  color: alpha(#ffffff, 0.55);
  min-width: 48px;
}
.playback-bar scale {
  margin: 4px 0 10px 0;
  padding: 0;
}
.playback-bar scale trough {
  min-height: 5px;
  border-radius: 99px;
  background-color: alpha(#ffffff, 0.12);
}
.playback-bar scale highlight {
  border-radius: 99px;
  background-color: #00a4dc;
}
.playback-bar scale slider {
  min-width: 14px;
  min-height: 14px;
  border-radius: 99px;
  background-color: #f2f2f2;
  border: none;
  box-shadow: 0 1px 3px alpha(#000000, 0.45);
  margin: -5px;
}
.playback-bar .play-toggle {
  min-width: 52px;
  min-height: 52px;
  padding: 0;
  border-radius: 9999px;
  border: none;
  background-image: none;
  background-color: #3a3a3e;
  color: #ffffff;
  box-shadow: 0 4px 14px alpha(#000000, 0.35);
  outline: none;
  transition: background-color 80ms ease-in, box-shadow 80ms ease-in;
}
.playback-bar .play-toggle:hover {
  background-color: #4a4a50;
}
.playback-bar .play-toggle:active {
  background-color: #1e1e22;
  box-shadow: inset 0 2px 6px alpha(#000000, 0.55);
}
.playback-bar .volume-toggle {
  min-width: 32px;
  min-height: 32px;
  padding: 0;
  border: none;
  background-image: none;
  background-color: transparent;
  box-shadow: none;
  color: alpha(#ffffff, 0.75);
}
.playback-bar .volume-toggle:hover {
  color: #ffffff;
  background-color: alpha(#ffffff, 0.08);
}
.playback-bar .volume-toggle image {
  color: inherit;
  -gtk-icon-shadow: none;
}
.playback-bar scale.volume-scale {
  margin: 0 0 0 2px;
  min-width: 110px;
}
.playback-bar scale.volume-scale.muted highlight {
  background-color: alpha(#ffffff, 0.30);
}
.playback-bar .play-toggle image {
  color: #ffffff;
  -gtk-icon-shadow: none;
}
)";

}  // namespace

PlaybackBar::PlaybackBar(Action on_play_pause, SeekAction on_seek)
    : Gtk::Box(Gtk::ORIENTATION_VERTICAL, 0),
      on_play_pause_(std::move(on_play_pause)),
      on_seek_(std::move(on_seek)),
      seek_scale_(Gtk::ORIENTATION_HORIZONTAL),
      volume_scale_(Gtk::ORIENTATION_HORIZONTAL) {
  get_style_context()->add_class("playback-bar");
  apply_styles();
  UiDebug::tag(*this, "page.player.controls");

  title_label_.set_halign(Gtk::ALIGN_START);
  title_label_.set_ellipsize(Pango::ELLIPSIZE_END);
  title_label_.set_hexpand(true);
  title_label_.get_style_context()->add_class("playback-title");
  UiDebug::tag(title_label_, "page.player.controls.title");
  pack_start(title_label_, Gtk::PACK_SHRINK);

  seek_scale_.set_range(0.0, 1.0);
  seek_scale_.set_draw_value(false);
  seek_scale_.set_hexpand(true);
  seek_scale_.set_can_focus(false);
  UiDebug::tag(seek_scale_, "page.player.controls.seek");
  seek_conn_ = seek_scale_.signal_value_changed().connect([] {});
  seek_scale_.signal_button_press_event().connect_notify(
      [this](GdkEventButton*) { seeking_ = true; });
  seek_scale_.signal_button_release_event().connect_notify(
      [this](GdkEventButton*) {
        seeking_ = false;
        if (on_seek_) {
          on_seek_(seek_scale_.get_value());
        }
      });
  pack_start(seek_scale_, Gtk::PACK_SHRINK);

  auto* row = Gtk::manage(new Gtk::Box(Gtk::ORIENTATION_HORIZONTAL, 0));
  row->set_valign(Gtk::ALIGN_CENTER);

  position_label_.set_text("0:00");
  position_label_.set_halign(Gtk::ALIGN_START);
  position_label_.set_valign(Gtk::ALIGN_CENTER);
  position_label_.get_style_context()->add_class("playback-time");
  UiDebug::tag(position_label_, "page.player.controls.position");

  duration_label_.set_text("0:00");
  duration_label_.set_halign(Gtk::ALIGN_END);
  duration_label_.set_valign(Gtk::ALIGN_CENTER);
  duration_label_.get_style_context()->add_class("playback-time");
  UiDebug::tag(duration_label_, "page.player.controls.duration");

  play_pause_btn_.get_style_context()->add_class("play-toggle");
  play_pause_btn_.set_relief(Gtk::RELIEF_NONE);
  play_pause_btn_.set_can_focus(false);
  play_pause_btn_.set_halign(Gtk::ALIGN_CENTER);
  play_pause_btn_.set_valign(Gtk::ALIGN_CENTER);
  play_pause_btn_.set_always_show_image(true);
  play_pause_btn_.set_label("");
  apply_play_pause_icon();
  play_pause_btn_.signal_clicked().connect([this] {
    JF_LOG_INFO("player", "play_pause_clicked", "playing", playing_);
    if (on_play_pause_) {
      on_play_pause_();
    }
  });
  UiDebug::tag(play_pause_btn_, "page.player.controls.play_pause");

  auto* left = Gtk::manage(new Gtk::Box(Gtk::ORIENTATION_HORIZONTAL, 0));
  left->set_hexpand(true);
  left->pack_start(position_label_, Gtk::PACK_SHRINK);

  auto* center = Gtk::manage(new Gtk::Box(Gtk::ORIENTATION_HORIZONTAL, 0));
  center->set_halign(Gtk::ALIGN_CENTER);
  center->pack_start(play_pause_btn_, Gtk::PACK_SHRINK);

  mute_btn_.get_style_context()->add_class("volume-toggle");
  mute_btn_.set_relief(Gtk::RELIEF_NONE);
  mute_btn_.set_can_focus(false);
  mute_btn_.set_valign(Gtk::ALIGN_CENTER);
  mute_btn_.set_always_show_image(true);
  mute_btn_.signal_clicked().connect([this] {
    const bool next = !muted_;
    JF_LOG_INFO("player", "mute_clicked", "muted", next);
    if (on_mute_) {
      on_mute_(next);
    }
  });
  UiDebug::tag(mute_btn_, "page.player.controls.mute");

  volume_scale_.set_range(0.0, 100.0);
  volume_scale_.set_increments(5.0, 10.0);
  volume_scale_.set_round_digits(0);
  volume_scale_.set_draw_value(false);
  volume_scale_.set_can_focus(false);
  volume_scale_.set_valign(Gtk::ALIGN_CENTER);
  volume_scale_.set_size_request(110, -1);
  volume_scale_.get_style_context()->add_class("volume-scale");
  volume_conn_ = volume_scale_.signal_value_changed().connect([this] {
    apply_volume_icon();
    if (on_volume_) {
      on_volume_(volume());
    }
  });
  UiDebug::tag(volume_scale_, "page.player.controls.volume");
  set_volume(80, false);

  auto* right = Gtk::manage(new Gtk::Box(Gtk::ORIENTATION_HORIZONTAL, 0));
  right->set_hexpand(true);
  // Bottom-right corner: [duration] [speaker] [slider]
  duration_label_.set_margin_end(14);
  right->pack_end(volume_scale_, Gtk::PACK_SHRINK);
  right->pack_end(mute_btn_, Gtk::PACK_SHRINK);
  right->pack_end(duration_label_, Gtk::PACK_SHRINK);

  row->pack_start(*left, Gtk::PACK_EXPAND_WIDGET);
  row->pack_start(*center, Gtk::PACK_SHRINK);
  row->pack_start(*right, Gtk::PACK_EXPAND_WIDGET);
  pack_start(*row, Gtk::PACK_SHRINK);
}

void PlaybackBar::apply_styles() {
  auto css = Gtk::CssProvider::create();
  css->load_from_data(kBarCss);
  auto screen = Gdk::Screen::get_default();
  if (screen) {
    Gtk::StyleContext::add_provider_for_screen(
        screen, css, GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
  }
}

void PlaybackBar::apply_play_pause_icon() {
  play_pause_btn_.set_image_from_icon_name(
      playing_ ? "media-playback-pause-symbolic"
               : "media-playback-start-symbolic",
      Gtk::ICON_SIZE_LARGE_TOOLBAR);
}

void PlaybackBar::set_title(const std::string& title) {
  title_label_.set_text(title);
}

void PlaybackBar::set_playing(bool playing) {
  playing_ = playing;
  apply_play_pause_icon();
}

void PlaybackBar::set_time(double pos, double duration) {
  if (seeking_) {
    return;
  }
  position_label_.set_text(format_time(pos));
  duration_label_.set_text(format_time(duration));
  seek_conn_.block();
  if (duration > 0.0 && std::isfinite(pos) && std::isfinite(duration)) {
    const double frac = std::clamp(pos / duration, 0.0, 1.0);
    seek_scale_.set_value(frac);
  } else {
    // Always clear the bar when duration is unknown — otherwise the previous
    // title's position sticks until the next duration event (visual jump).
    seek_scale_.set_value(0.0);
  }
  seek_conn_.unblock();
}

void PlaybackBar::set_volume_handler(VolumeAction handler) {
  on_volume_ = std::move(handler);
}

void PlaybackBar::set_mute_handler(MuteAction handler) {
  on_mute_ = std::move(handler);
}

int PlaybackBar::volume() const {
  return static_cast<int>(std::lround(volume_scale_.get_value()));
}

void PlaybackBar::set_volume(int volume, bool muted) {
  muted_ = muted;
  volume_conn_.block();
  volume_scale_.set_value(std::clamp(volume, 0, 100));
  volume_conn_.unblock();
  apply_volume_icon();
}

void PlaybackBar::apply_volume_icon() {
  const int v = volume();
  const char* icon = (muted_ || v == 0) ? "audio-volume-muted-symbolic"
                     : v < 34           ? "audio-volume-low-symbolic"
                     : v < 67           ? "audio-volume-medium-symbolic"
                                        : "audio-volume-high-symbolic";
  mute_btn_.set_image_from_icon_name(icon, Gtk::ICON_SIZE_BUTTON);
  mute_btn_.set_tooltip_text(muted_ ? "Unmute (m)" : "Mute (m)");
  volume_scale_.set_tooltip_text("Volume " + std::to_string(v) + "%  (+ / -)");
  auto ctx = volume_scale_.get_style_context();
  if (muted_) {
    ctx->add_class("muted");
  } else {
    ctx->remove_class("muted");
  }
}

void PlaybackBar::reset() {
  seeking_ = false;
  set_title("");
  set_playing(false);
  set_time(0.0, 0.0);
}

}  // namespace jf
