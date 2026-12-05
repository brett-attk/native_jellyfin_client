#include "view/main_window.hpp"

#include "infra/app_icon.hpp"
#include "infra/constants.hpp"
#include "infra/logging.hpp"
#include "infra/ui_debug.hpp"
#include "model/playback_quality.hpp"
#include "presenter/main_presenter.hpp"
#include "view/dialogs.hpp"

#include <gdk/gdkx.h>
#include <X11/Xlib.h>

namespace jf {
namespace {

/** Invisible 1x1 cursor for the embedded mpv X window (GDK set_cursor is ignored there). */
Cursor x11_blank_cursor(Display* dpy, Window root) {
  static Display* cached_dpy = nullptr;
  static Cursor cached = None;
  if (cached != None && cached_dpy == dpy) {
    return cached;
  }
  if (cached != None && cached_dpy && cached_dpy != dpy) {
    XFreeCursor(cached_dpy, cached);
    cached = None;
  }
  char data[1] = {0};
  Pixmap pix = XCreateBitmapFromData(dpy, root, data, 1, 1);
  if (!pix) {
    return None;
  }
  XColor black{};
  cached = XCreatePixmapCursor(dpy, pix, pix, &black, &black, 0, 0);
  XFreePixmap(dpy, pix);
  cached_dpy = dpy;
  return cached;
}

void x11_set_video_cursor_blank(Gtk::Widget& video, bool blank) {
  auto gwin = video.get_window();
  if (!gwin || !GDK_IS_X11_WINDOW(gwin->gobj())) {
    return;
  }
  Display* dpy = GDK_WINDOW_XDISPLAY(gwin->gobj());
  const Window xid = gdk_x11_window_get_xid(gwin->gobj());
  if (!dpy || !xid) {
    return;
  }
  Cursor c = None;
  if (blank) {
    c = x11_blank_cursor(dpy, xid);
    if (c == None) {
      return;
    }
  }
  auto apply = [&](Window w) {
    if (blank) {
      XDefineCursor(dpy, w, c);
    } else {
      XUndefineCursor(dpy, w);
    }
  };
  apply(xid);
  // mpv/x11 may draw in a child of the embed wid — blank those too.
  Window root = 0;
  Window parent = 0;
  Window* children = nullptr;
  unsigned n = 0;
  if (XQueryTree(dpy, xid, &root, &parent, &children, &n) && children) {
    for (unsigned i = 0; i < n; ++i) {
      apply(children[i]);
    }
    XFree(children);
  }
  XFlush(dpy);
}

std::string track_label(const MediaTrack& t) {
  std::string label;
  if (!t.title.empty()) {
    label = t.title;
  } else if (!t.lang.empty()) {
    label = t.lang;
  } else {
    label = "Track " + std::to_string(t.id);
  }
  if (!t.lang.empty() && !t.title.empty()) {
    label += " (" + t.lang + ")";
  }
  if (t.selected) {
    label = "● " + label;
  }
  return label;
}

}  // namespace

MainWindow::MainWindow() : Gtk::ApplicationWindow() {
  set_title("Native Linux Jellyfin Client");
  set_default_size(1280, 720);
  set_border_width(0);
  if (auto icon = load_app_icon(256)) {
    set_icon(icon);
  }
  build_ui();
  presenter_ = std::make_unique<MainPresenter>(*this);
}

MainWindow::~MainWindow() {
  pointer_poll_conn_.disconnect();
}

void MainWindow::build_ui() {
  auto* outer = Gtk::manage(new Gtk::Box(Gtk::ORIENTATION_VERTICAL, 0));
  add(*outer);

  build_menu_bar();
  outer->pack_start(menu_bar_, Gtk::PACK_SHRINK);
  signal_delete_event().connect(
      [](GdkEventAny*) {
        JF_LOG_INFO("ui", "window_close");
        return false;  // let GTK close the window
      },
      false);

  nav_box_.set_border_width(6);
  home_btn_.signal_clicked().connect([this] {
    if (presenter_) {
      presenter_->show_home();
    }
  });
  search_entry_.set_placeholder_text("Search…");
  search_entry_.signal_activate().connect([this] {
    if (presenter_) {
      presenter_->search(search_entry_.get_text());
    }
  });
  // Hidden until a title is loaded; returns to the (paused) player.
  now_playing_btn_.set_label("Now Playing");
  now_playing_btn_.set_image_from_icon_name("media-playback-start-symbolic",
                                            Gtk::ICON_SIZE_BUTTON);
  now_playing_btn_.set_always_show_image(true);
  now_playing_btn_.set_can_focus(false);
  now_playing_btn_.set_no_show_all(true);
  now_playing_btn_.set_visible(false);
  now_playing_btn_.signal_clicked().connect([this] {
    if (presenter_) {
      presenter_->show_now_playing();
    }
  });
  fullscreen_btn_.set_relief(Gtk::RELIEF_NONE);
  fullscreen_btn_.set_can_focus(false);
  fullscreen_btn_.set_tooltip_text("Fullscreen");
  fullscreen_btn_.set_halign(Gtk::ALIGN_END);
  fullscreen_btn_.set_valign(Gtk::ALIGN_CENTER);
  // Only show on the player page; keep out of show_all() on other screens.
  fullscreen_btn_.set_no_show_all(true);
  fullscreen_btn_.set_visible(false);
  set_fullscreen_icon(false);
  fullscreen_btn_.signal_clicked().connect([this] {
    if (presenter_) {
      presenter_->fullscreen_clicked();
    }
  });

  nav_box_.pack_start(home_btn_, Gtk::PACK_SHRINK);
  nav_box_.pack_start(library_nav_box_, Gtk::PACK_SHRINK);
  nav_box_.pack_start(search_entry_, Gtk::PACK_SHRINK);
  nav_box_.pack_end(fullscreen_btn_, Gtk::PACK_SHRINK);
  nav_box_.pack_end(now_playing_btn_, Gtk::PACK_SHRINK);
  outer->pack_start(nav_box_, Gtk::PACK_SHRINK);

  content_stack_.set_transition_type(Gtk::STACK_TRANSITION_TYPE_CROSSFADE);
  content_stack_.add(library_, "library");
  content_stack_.add(detail_, "detail");

  video_area_.set_visible_window(true);
  video_area_.set_hexpand(true);
  video_area_.set_vexpand(true);
  video_area_.set_halign(Gtk::ALIGN_FILL);
  video_area_.set_valign(Gtk::ALIGN_FILL);
  video_area_.set_size_request(320, 180);
  Gdk::RGBA bg;
  bg.set_rgba(0.0, 0.0, 0.0, 1.0);
  video_area_.override_background_color(bg);
  video_area_.set_double_buffered(false);

  controls_ = Gtk::manage(new PlaybackBar(
      [this] {
        if (presenter_) presenter_->toggle_pause();
      },
      [this](double frac) {
        if (presenter_) presenter_->seek_fraction(frac);
      }));
  controls_->set_volume_handler([this](int volume) {
    if (presenter_) presenter_->volume_changed(volume);
  });
  controls_->set_mute_handler([this](bool muted) {
    if (presenter_) presenter_->mute_toggled(muted);
  });

  player_box_.set_hexpand(true);
  player_box_.set_vexpand(true);
  player_box_.pack_start(video_area_, Gtk::PACK_EXPAND_WIDGET);
  player_box_.pack_start(*controls_, Gtk::PACK_SHRINK);
  content_stack_.add(player_box_, "player");
  content_stack_.set_hexpand(true);
  content_stack_.set_vexpand(true);

  outer->pack_start(content_stack_, Gtk::PACK_EXPAND_WIDGET);
  tag_static_widgets();
  show_page("library");
}

void MainWindow::build_menu_bar() {
  auto* server_menu = Gtk::manage(new Gtk::Menu());
  auto* server_root = Gtk::manage(new Gtk::MenuItem("Server"));
  server_root->set_submenu(*server_menu);
  menu_bar_.append(*server_root);
  UiDebug::tag(*server_root, "menu.server");

  auto* connect = Gtk::manage(new Gtk::MenuItem("Connect / Change server…"));
  connect->signal_activate().connect([this] {
    if (presenter_) presenter_->show_connect();
  });
  server_menu->append(*connect);
  UiDebug::tag(*connect, "menu.server.connect");

  auto* disconnect = Gtk::manage(new Gtk::MenuItem("Disconnect"));
  disconnect->signal_activate().connect([this] {
    if (presenter_) presenter_->disconnect();
  });
  server_menu->append(*disconnect);
  UiDebug::tag(*disconnect, "menu.server.disconnect");

  playback_menu_ = Gtk::manage(new Gtk::Menu());
  auto* playback_root = Gtk::manage(new Gtk::MenuItem("Playback"));
  playback_root->set_submenu(*playback_menu_);
  menu_bar_.append(*playback_root);
  UiDebug::tag(*playback_root, "menu.playback");

  auto* vol_down = Gtk::manage(new Gtk::MenuItem("Volume down"));
  vol_down->signal_activate().connect([this] {
    if (presenter_) presenter_->volume_down();
  });
  playback_menu_->append(*vol_down);

  auto* vol_up = Gtk::manage(new Gtk::MenuItem("Volume up"));
  vol_up->signal_activate().connect([this] {
    if (presenter_) presenter_->volume_up();
  });
  playback_menu_->append(*vol_up);

  mute_item_ = Gtk::manage(new Gtk::CheckMenuItem("Mute"));
  mute_conn_ = mute_item_->signal_toggled().connect([this] {
    if (presenter_) presenter_->mute_toggled(mute_item_->get_active());
  });
  playback_menu_->append(*mute_item_);


  auto* fullscreen = Gtk::manage(new Gtk::MenuItem("Fullscreen"));
  fullscreen->signal_activate().connect([this] {
    if (presenter_) presenter_->fullscreen_clicked();
  });
  playback_menu_->append(*fullscreen);

  playback_menu_->append(*Gtk::manage(new Gtk::SeparatorMenuItem()));

  audio_menu_ = Gtk::manage(new Gtk::Menu());
  auto* audio_root = Gtk::manage(new Gtk::MenuItem("Audio"));
  audio_root->set_submenu(*audio_menu_);
  playback_menu_->append(*audio_root);

  subtitle_menu_ = Gtk::manage(new Gtk::Menu());
  auto* sub_root = Gtk::manage(new Gtk::MenuItem("Subtitles"));
  sub_root->set_submenu(*subtitle_menu_);
  playback_menu_->append(*sub_root);

  quality_menu_ = Gtk::manage(new Gtk::Menu());
  auto* quality_root = Gtk::manage(new Gtk::MenuItem("Quality"));
  quality_root->set_submenu(*quality_menu_);
  playback_menu_->append(*quality_root);

  rebuild_audio_menu();
  rebuild_subtitle_menu();
  build_quality_menu();

  auto* settings_menu = Gtk::manage(new Gtk::Menu());
  auto* settings_root = Gtk::manage(new Gtk::MenuItem("Settings"));
  settings_root->set_submenu(*settings_menu);
  menu_bar_.append(*settings_root);
  UiDebug::tag(*settings_root, "menu.settings");

  // Saved in settings.json; the presenter syncs the check state at startup.
  osc_item_ = Gtk::manage(
      new Gtk::CheckMenuItem("Player on-screen controls (OSC)"));
  osc_item_->set_active(false);
  osc_conn_ = osc_item_->signal_toggled().connect([this] {
    if (presenter_) presenter_->osc_toggled(osc_item_->get_active());
  });
  settings_menu->append(*osc_item_);
  UiDebug::tag(*osc_item_, "menu.settings.osc");

  auto* developer_menu = Gtk::manage(new Gtk::Menu());
  auto* developer_root = Gtk::manage(new Gtk::MenuItem("Developer"));
  developer_root->set_submenu(*developer_menu);
  menu_bar_.append(*developer_root);
  UiDebug::tag(*developer_root, "menu.developer");

  debug_item_ = Gtk::manage(new Gtk::CheckMenuItem("Debug Mode"));
  UiDebug::tag(*debug_item_, "menu.developer.debug_mode");
  debug_conn_ = debug_item_->signal_toggled().connect([this] {
    set_debug_mode(debug_item_->get_active());
  });
  developer_menu->append(*debug_item_);

  auto* help_menu = Gtk::manage(new Gtk::Menu());
  auto* help_root = Gtk::manage(new Gtk::MenuItem("Help"));
  help_root->set_submenu(*help_menu);
  menu_bar_.append(*help_root);

  auto* open_logs = Gtk::manage(new Gtk::MenuItem("Open log file…"));
  open_logs->signal_activate().connect([this] { open_log_file(*this); });
  help_menu->append(*open_logs);

  auto* about = Gtk::manage(new Gtk::MenuItem("About"));
  about->signal_activate().connect([this] {
    JF_LOG_INFO("ui", "about_opened");
    show_about_dialog(*this);
  });
  help_menu->append(*about);
  UiDebug::tag(*help_root, "menu.help");
  UiDebug::tag(*open_logs, "menu.help.open_log");
  UiDebug::tag(*about, "menu.help.about");
}

void MainWindow::tag_static_widgets() {
  UiDebug::tag(*this, "window");
  UiDebug::tag(menu_bar_, "menu");
  UiDebug::tag(nav_box_, "nav");
  UiDebug::tag(home_btn_, "nav.home");
  UiDebug::tag(library_nav_box_, "nav.libraries");
  UiDebug::tag(search_entry_, "nav.search");
  UiDebug::tag(fullscreen_btn_, "nav.fullscreen");
  UiDebug::tag(content_stack_, "pages");
  UiDebug::tag(library_, "page.library");
  UiDebug::tag(detail_, "page.detail");
  UiDebug::tag(player_box_, "page.player");
  UiDebug::tag(video_area_, "page.player.video");
  if (controls_) {
    UiDebug::tag(*controls_, "page.player.controls");
  }
}

void MainWindow::clear_menu(Gtk::Menu* menu) {
  if (!menu) {
    return;
  }
  while (!menu->get_children().empty()) {
    menu->remove(*menu->get_children().front());
  }
}

void MainWindow::rebuild_audio_menu() {
  if (!audio_menu_) {
    return;
  }
  clear_menu(audio_menu_);
  bool any = false;
  for (const auto& t : tracks_) {
    if (t.type != "audio") {
      continue;
    }
    any = true;
    auto* item = Gtk::manage(new Gtk::MenuItem(track_label(t)));
    const int id = t.id;
    item->signal_activate().connect([this, id] {
      if (presenter_) presenter_->select_audio(id);
    });
    audio_menu_->append(*item);
  }
  if (!any) {
    auto* empty = Gtk::manage(new Gtk::MenuItem("(none)"));
    empty->set_sensitive(false);
    audio_menu_->append(*empty);
  }
  audio_menu_->show_all();
}

void MainWindow::rebuild_subtitle_menu() {
  if (!subtitle_menu_) {
    return;
  }
  clear_menu(subtitle_menu_);
  auto* none = Gtk::manage(new Gtk::MenuItem(
      selected_subtitle_index_ < 0 ? "● None" : "  None"));
  none->signal_activate().connect([this] {
    if (presenter_) presenter_->select_subtitle_stream(-1);
  });
  subtitle_menu_->append(*none);

  for (const auto& s : subtitle_streams_) {
    std::string label = s.display_title;
    if (label.empty()) {
      label = !s.language.empty() ? s.language : ("Subtitle " + std::to_string(s.index));
    }
    if (s.is_forced) {
      label += " (Forced)";
    }
    if (s.index == selected_subtitle_index_) {
      label = "● " + label;
    } else {
      label = "  " + label;
    }
    auto* item = Gtk::manage(new Gtk::MenuItem(label));
    const int index = s.index;
    item->signal_activate().connect([this, index] {
      if (presenter_) presenter_->select_subtitle_stream(index);
    });
    subtitle_menu_->append(*item);
  }

  if (subtitle_streams_.empty()) {
    auto* empty = Gtk::manage(new Gtk::MenuItem("(none available)"));
    empty->set_sensitive(false);
    subtitle_menu_->append(*empty);
  }
  subtitle_menu_->show_all();
}

void MainWindow::build_quality_menu() {
  if (!quality_menu_) {
    return;
  }
  for (auto& conn : quality_conns_) {
    conn.disconnect();
  }
  quality_conns_.clear();
  quality_items_.clear();
  clear_menu(quality_menu_);

  quality_group_ = Gtk::RadioButtonGroup();
  for (const auto& preset : quality_presets()) {
    const int bps = preset.max_bitrate_bps;
    auto* item =
        Gtk::manage(new Gtk::RadioMenuItem(quality_group_, preset.label));
    auto conn = item->signal_toggled().connect([this, item, bps] {
      if (!item->get_active()) {
        return;
      }
      if (presenter_) {
        presenter_->set_quality(bps);
      }
    });
    quality_conns_.push_back(conn);
    quality_items_.push_back(item);
    quality_menu_->append(*item);
  }
  quality_menu_->show_all();
  sync_quality_menu();
}

void MainWindow::sync_quality_menu() {
  const auto& presets = quality_presets();
  for (size_t i = 0; i < quality_items_.size() && i < presets.size(); ++i) {
    if (presets[i].max_bitrate_bps != max_bitrate_bps_) {
      continue;
    }
    if (i < quality_conns_.size()) {
      quality_conns_[i].block();
    }
    quality_items_[i]->set_active(true);
    if (i < quality_conns_.size()) {
      quality_conns_[i].unblock();
    }
    break;
  }
}

void MainWindow::set_tracks(const std::vector<MediaTrack>& tracks) {
  tracks_ = tracks;
  rebuild_audio_menu();
}

void MainWindow::set_subtitle_streams(
    const std::vector<api::MediaStream>& streams) {
  subtitle_streams_.clear();
  for (const auto& s : streams) {
    if (s.type == "Subtitle") {
      subtitle_streams_.push_back(s);
    }
  }
  selected_subtitle_index_ = -1;
  rebuild_subtitle_menu();
}

void MainWindow::set_selected_subtitle(int stream_index) {
  selected_subtitle_index_ = stream_index;
  rebuild_subtitle_menu();
}

void MainWindow::set_quality(int max_bitrate_bps) {
  max_bitrate_bps_ = max_bitrate_bps;
  sync_quality_menu();
}

void MainWindow::set_muted(bool muted) {
  if (!mute_item_) {
    return;
  }
  mute_conn_.block();
  mute_item_->set_active(muted);
  mute_conn_.unblock();
}

void MainWindow::set_osc_active(bool enabled) {
  if (!osc_item_) {
    return;
  }
  osc_conn_.block();
  osc_item_->set_active(enabled);
  osc_conn_.unblock();
}

void MainWindow::show_page(const std::string& name) {
  const Glib::ustring current = content_stack_.get_visible_child_name();
  JF_LOG_INFO("nav", "show_page", "from", current.c_str(), "to", name);
  if (name == "player" && current != "player" && !current.empty()) {
    page_before_player_ = current;
  }
  content_stack_.set_visible_child(name);
  fullscreen_btn_.set_visible(name == "player");
  now_playing_btn_.set_visible(!now_playing_title_.empty() && name != "player");
  // After the switch so the presenter sees the new page.
  if (presenter_ && current == "player" && name != "player") {
    presenter_->on_player_left();
  }
}

std::string MainWindow::current_page() const {
  return content_stack_.get_visible_child_name();
}

void MainWindow::leave_player() {
  if (current_page() == "player") {
    show_page(page_before_player_.empty() ? "library" : page_before_player_);
  }
}

void MainWindow::set_now_playing(const std::string& title) {
  now_playing_title_ = title;
  now_playing_btn_.set_tooltip_text(title.empty() ? "" : "Return to " + title);
  // Hidden on the player page itself; show_page() re-evaluates on each switch.
  now_playing_btn_.set_visible(!title.empty() && current_page() != "player");
}

void MainWindow::set_chrome_visible(bool visible) {
  menu_bar_.set_visible(visible);
  nav_box_.set_visible(visible);
  if (controls_) {
    controls_->set_visible(visible);
  }
}

void MainWindow::set_nav_sensitive(bool sensitive) {
  home_btn_.set_sensitive(sensitive);
  search_entry_.set_sensitive(sensitive);
  now_playing_btn_.set_sensitive(sensitive);
  for (auto* btn : library_nav_buttons_) {
    if (btn) {
      btn->set_sensitive(sensitive);
    }
  }
}

void MainWindow::clear_library_views() {
  for (auto* child : library_nav_box_.get_children()) {
    library_nav_box_.remove(*child);
  }
  library_nav_buttons_.clear();
}

void MainWindow::set_library_views(const std::vector<api::MediaItem>& views) {
  clear_library_views();
  for (const auto& view : views) {
    auto* btn = Gtk::manage(new Gtk::Button(view.name));
    api::MediaItem copy = view;
    btn->signal_clicked().connect([this, copy] {
      if (presenter_) {
        presenter_->show_library_view(copy);
      }
    });
    const std::string id =
        view.id.empty() ? ("nav.library." + view.name)
                        : ("nav.library." + view.id);
    UiDebug::tag(*btn, id);
    library_nav_box_.pack_start(*btn, Gtk::PACK_SHRINK);
    library_nav_buttons_.push_back(btn);
  }
  library_nav_box_.show_all();
  set_nav_sensitive(home_btn_.get_sensitive());
  if (UiDebug::enabled()) {
    UiDebug::refresh(*this);
  }
}

void MainWindow::show_error(const std::string& message) {
  show_error_dialog(*this, message);
}

void MainWindow::set_fullscreen_icon(bool fullscreen) {
  fullscreen_btn_.set_image_from_icon_name(
      fullscreen ? "view-restore-symbolic" : "view-fullscreen-symbolic",
      Gtk::ICON_SIZE_LARGE_TOOLBAR);
  fullscreen_btn_.set_always_show_image(true);
  fullscreen_btn_.set_label("");
  fullscreen_btn_.set_tooltip_text(fullscreen ? "Exit fullscreen"
                                              : "Fullscreen");
}

void MainWindow::set_pointer_hidden_handler(
    std::function<void(bool hidden)> handler) {
  pointer_hidden_handler_ = std::move(handler);
}

void MainWindow::show_pointer() {
  const bool was_hidden = pointer_hidden_;
  pointer_hidden_ = false;
  if (auto win = get_window()) {
    win->set_cursor(Glib::RefPtr<Gdk::Cursor>());
  }
  x11_set_video_cursor_blank(video_area_, false);
  if (was_hidden && pointer_hidden_handler_) {
    pointer_hidden_handler_(false);
  }
}

void MainWindow::hide_pointer() {
  if (pointer_hidden_) {
    // Re-assert blank: mpv may redefine the cursor after internal mouse events.
    x11_set_video_cursor_blank(video_area_, true);
    return;
  }
  if (auto display = get_display() ? get_display() : Gdk::Display::get_default()) {
    if (auto win = get_window()) {
      win->set_cursor(Gdk::Cursor::create(display, Gdk::BLANK_CURSOR));
    }
  }
  x11_set_video_cursor_blank(video_area_, true);
  pointer_hidden_ = true;
  if (pointer_hidden_handler_) {
    pointer_hidden_handler_(true);
  }
}

bool MainWindow::poll_pointer_autohide() {
  if (!pointer_autohide_) {
    return false;
  }
  auto display = get_display();
  if (!display) {
    display = Gdk::Display::get_default();
  }
  if (!display) {
    return true;
  }

  int x = 0;
  int y = 0;
#if GTK_CHECK_VERSION(3, 20, 0)
  if (auto seat = display->get_default_seat()) {
    if (auto device = seat->get_pointer()) {
      device->get_position(x, y);
    }
  }
#else
  display->get_pointer(x, y);
#endif

  if (x != pointer_last_x_ || y != pointer_last_y_) {
    pointer_last_x_ = x;
    pointer_last_y_ = y;
    pointer_idle_ms_ = 0;
    show_pointer();
    return true;
  }

  pointer_idle_ms_ += constants::kFullscreenCursorPollMs;
  if (pointer_idle_ms_ >= constants::kFullscreenCursorHideMs) {
    hide_pointer();
  }
  return true;
}

void MainWindow::set_pointer_autohide(bool enabled) {
  pointer_autohide_ = enabled;
  pointer_poll_conn_.disconnect();
  pointer_idle_ms_ = 0;
  pointer_last_x_ = -1;
  pointer_last_y_ = -1;
  if (!enabled) {
    show_pointer();
    return;
  }
  // Poll display pointer — embedded mpv owns the video X window, so GTK
  // motion signals often never fire over the picture.
  pointer_poll_conn_ = Glib::signal_timeout().connect(
      sigc::mem_fun(*this, &MainWindow::poll_pointer_autohide),
      constants::kFullscreenCursorPollMs);
}

void MainWindow::set_debug_mode(bool enabled) {
  if (debug_item_ && debug_item_->get_active() != enabled) {
    debug_conn_.block();
    debug_item_->set_active(enabled);
    debug_conn_.unblock();
  }
  UiDebug::set_enabled(enabled);
  // Debug Mode also unlocks DEBUG log lines (unless JF_LOG_LEVEL is stricter).
  set_log_level(enabled ? LogLevel::Debug : LogLevel::Info);
  JF_LOG_INFO("ui", "debug_mode", "enabled", enabled);
  UiDebug::refresh(*this);
}

bool MainWindow::debug_mode() const { return UiDebug::enabled(); }

}  // namespace jf
