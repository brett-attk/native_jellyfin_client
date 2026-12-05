/**
 * @file main_window.hpp
 * @brief Top-level window: menus, nav, content stack (library / detail / player).
 *
 * Owns MainPresenter. Pages are named children of content_stack_: "library",
 * "detail", and "player".
 */
#pragma once

#include "infra/mpv_player.hpp"
#include "jellyfin/models.hpp"
#include "view/detail_view.hpp"
#include "view/library_view.hpp"
#include "view/playback_bar.hpp"

#include <functional>
#include <memory>
#include <string>
#include <vector>

#include <gtkmm.h>

namespace jf {

class MainPresenter;

class MainWindow : public Gtk::ApplicationWindow {
 public:
  MainWindow();
  ~MainWindow() override;

  LibraryView& library() { return library_; }
  DetailView& detail() { return detail_; }
  PlaybackBar& controls() { return *controls_; }
  Gtk::EventBox& video_area() { return video_area_; }
  Gtk::Stack& content_stack() { return content_stack_; }
  Gtk::SearchEntry& search_entry() { return search_entry_; }

  /**
   * Switch visible stack page: "library", "detail", or "player".
   * Leaving "player" tells the presenter (which pauses playback); entering it
   * remembers the page to return to.
   */
  void show_page(const std::string& name);
  /** Visible stack page name. */
  std::string current_page() const;
  /** Return from the player to the page it was entered from. */
  void leave_player();
  /**
   * Nav "Now Playing" button: shown with @p title while a title is loaded in
   * the player, except on the player page itself; an empty title hides it.
   */
  void set_now_playing(const std::string& title);
  bool now_playing_visible() const { return now_playing_btn_.get_visible(); }
  /** Show/hide menu + nav chrome (hidden during fullscreen watch). */
  void set_chrome_visible(bool visible);
  void set_nav_sensitive(bool sensitive);
  void show_error(const std::string& message);
  void set_fullscreen_icon(bool fullscreen);
  /** Hide the pointer after idle while watching fullscreen; restore on move. */
  void set_pointer_autohide(bool enabled);
  /** Optional hook (e.g. mpv cursor-autohide) when pointer visibility changes. */
  void set_pointer_hidden_handler(std::function<void(bool hidden)> handler);

  /** Rebuild library nav buttons from server views (Live TV already filtered). */
  void set_library_views(const std::vector<api::MediaItem>& views);
  void clear_library_views();

  void set_tracks(const std::vector<MediaTrack>& tracks);
  /** Jellyfin subtitle offerings for the current title (Playback → Subtitles). */
  void set_subtitle_streams(const std::vector<api::MediaStream>& streams);
  void set_selected_subtitle(int stream_index);
  void set_quality(int max_bitrate_bps);
  void set_muted(bool muted);
  void set_osc_active(bool enabled);
  void set_debug_mode(bool enabled);
  bool debug_mode() const;

 private:
  void build_ui();
  void build_menu_bar();
  void tag_static_widgets();
  void clear_menu(Gtk::Menu* menu);
  void rebuild_audio_menu();
  void rebuild_subtitle_menu();
  void build_quality_menu();
  void sync_quality_menu();
  void show_pointer();
  void hide_pointer();
  bool poll_pointer_autohide();

  Gtk::MenuBar menu_bar_;
  Gtk::Menu* playback_menu_ = nullptr;
  Gtk::Menu* audio_menu_ = nullptr;
  Gtk::Menu* subtitle_menu_ = nullptr;
  Gtk::Menu* quality_menu_ = nullptr;
  Gtk::CheckMenuItem* mute_item_ = nullptr;
  Gtk::CheckMenuItem* osc_item_ = nullptr;
  Gtk::CheckMenuItem* debug_item_ = nullptr;
  sigc::connection mute_conn_;
  sigc::connection osc_conn_;
  sigc::connection debug_conn_;

  Gtk::RadioButtonGroup quality_group_;
  std::vector<Gtk::RadioMenuItem*> quality_items_;
  std::vector<sigc::connection> quality_conns_;

  Gtk::Box nav_box_{Gtk::ORIENTATION_HORIZONTAL, 6};
  Gtk::Button home_btn_{"Home"};
  Gtk::Box library_nav_box_{Gtk::ORIENTATION_HORIZONTAL, 6};
  std::vector<Gtk::Button*> library_nav_buttons_;
  Gtk::SearchEntry search_entry_;
  Gtk::Button now_playing_btn_;
  Gtk::Button fullscreen_btn_;
  std::string page_before_player_ = "library";
  std::string now_playing_title_;  // empty = nothing loaded

  Gtk::Stack content_stack_;
  LibraryView library_;
  DetailView detail_;

  Gtk::EventBox video_area_;
  PlaybackBar* controls_ = nullptr;
  Gtk::Box player_box_{Gtk::ORIENTATION_VERTICAL, 0};

  std::vector<MediaTrack> tracks_;
  std::vector<api::MediaStream> subtitle_streams_;
  int max_bitrate_bps_ = 0;
  int selected_subtitle_index_ = -1;  // Jellyfin MediaStream.Index; -1 = none

  bool pointer_autohide_ = false;
  bool pointer_hidden_ = false;
  int pointer_last_x_ = -1;
  int pointer_last_y_ = -1;
  unsigned pointer_idle_ms_ = 0;
  sigc::connection pointer_poll_conn_;
  std::function<void(bool hidden)> pointer_hidden_handler_;

  std::unique_ptr<MainPresenter> presenter_;
};

}  // namespace jf
