#include "presenter/main_presenter.hpp"

#include "infra/constants.hpp"
#include "infra/logging.hpp"
#include "jellyfin/parse.hpp"
#include "model/playback_quality.hpp"
#include "model/session_store.hpp"
#include "view/main_window.hpp"

#include <gdk/gdkx.h>
#include <gtkmm.h>

#include <algorithm>
#include <chrono>
#include <thread>

namespace jf {

MainPresenter::MainPresenter(MainWindow& window)
    : window_(window),
      player_(false),
      settings_(load_settings()),
      alive_(std::make_shared<std::atomic<bool>>(true)) {
  player_.set_osc_enabled(settings_.osc_enabled);
  player_.set_volume(settings_.volume);
  sync_volume_ui();
  {
    auto alive = alive_;
    system_volume_.start([this, alive](int percent, bool muted) {
      // libpulse thread -> GTK loop.
      Glib::signal_idle().connect_once([this, alive, percent, muted] {
        if (!alive->load()) return;
        on_system_volume(percent, muted);
      });
    });
  }

  window_.set_osc_active(settings_.osc_enabled);
  window_.set_quality(settings_.max_bitrate_bps);
  window_.set_pointer_hidden_handler(
      [this](bool hidden) { player_.set_cursor_hidden(hidden); });

  window_.library().set_item_activated(
      [this](const api::MediaItem& item) { open_item(item, /*push_current=*/false); });
  window_.detail().set_back_handler([this] { navigate_back(); });
  window_.detail().set_play_handler(
      [this](const api::MediaItem& item) { confirm_and_play(item); });
  window_.detail().set_child_handler(
      [this](const api::MediaItem& item) { open_item(item, /*push_current=*/true); });

  window_.video_area().signal_realize().connect(
      sigc::mem_fun(*this, &MainPresenter::on_video_realize));
  window_.video_area().signal_size_allocate().connect(
      [this](Gtk::Allocation&) {
        if (!player_.ready()) {
          return;
        }
        // Debounce: size-allocate fires very frequently; keep mpv off the UI
        // thread hot path.
        resize_debounce_conn_.disconnect();
        resize_debounce_conn_ = Glib::signal_timeout().connect(
            [this] {
              if (alive_->load() && player_.ready()) {
                player_.notify_resize();
              }
              return false;
            },
            constants::kVideoResizeDebounceMs);
      });
  window_.signal_key_press_event().connect(
      sigc::mem_fun(*this, &MainPresenter::on_key_press), false);

  player_.set_fullscreen_handler([this](bool enabled) {
    Glib::signal_idle().connect_once([this, enabled] {
      if (!alive_->load()) return;
      apply_fullscreen_ui(enabled);
    });
  });
  player_.set_time_handler([this](double pos, double duration) {
    // Only touch atomics here (mpv worker thread). Gate UI on playback_gen_.
    const std::uint64_t gen = playback_gen_.load();
    pending_time_pos_.store(pos);
    pending_time_dur_.store(duration);
    bool expected = false;
    if (!time_ui_pending_.compare_exchange_strong(expected, true)) {
      return;  // coalesced — avoid flooding the GTK main loop
    }
    Glib::signal_timeout().connect(
        [this, gen] {
          time_ui_pending_.store(false);
          if (!alive_->load() || !playback_.active ||
              gen != playback_gen_.load()) {
            return false;
          }
          window_.controls().set_time(pending_time_pos_.load(),
                                      pending_time_dur_.load());
          return false;
        },
        constants::kTimeUiThrottleMs);
  });
  player_.set_pause_handler([this](bool paused) {
    const std::uint64_t gen = playback_gen_.load();
    Glib::signal_idle().connect_once([this, paused, gen] {
      if (!alive_->load() || !playback_.active ||
          gen != playback_gen_.load()) {
        return;
      }
      window_.controls().set_playing(!paused);
      // Flush resume position immediately on pause/unpause.
      session_report_progress(/*force=*/true);
    });
  });
  player_.set_tracks_handler([this](std::vector<MediaTrack> tracks) {
    const std::uint64_t gen = playback_gen_.load();
    Glib::signal_idle().connect_once(
        [this, gen, tracks = std::move(tracks)]() mutable {
          if (!alive_->load() || !playback_.active ||
              gen != playback_gen_.load()) {
            return;
          }
          window_.set_tracks(tracks);
        });
  });
  player_.set_end_handler([this] {
    const std::uint64_t gen = playback_gen_.load();
    JF_LOG_INFO("player", "play_end_eof");
    Glib::signal_idle().connect_once([this, gen] {
      if (!alive_->load() || gen != playback_gen_.load()) {
        return;
      }
      stop_playback();
      window_.leave_player();
    });
  });

  progress_conn_ = Glib::signal_timeout().connect(
      [this] {
        if (playback_.active) {
          session_report_progress(/*force=*/false);
        }
        return true;
      },
      constants::kProgressReportIntervalMs);

  try_restore_session();
}

MainPresenter::~MainPresenter() {
  progress_conn_.disconnect();
  resize_debounce_conn_.disconnect();
  volume_save_conn_.disconnect();  // volume is saved below with settings
  system_volume_.stop();
  // Flush Stopped synchronously on exit so resume position is not lost if the
  // process is torn down before a detached HTTP thread finishes.
  if (playback_.active) {
    const int64_t ticks = capture_position_ticks();
    const auto item_id = playback_.item.id;
    const auto source = playback_.media_source_id;
    const auto session = playback_.play_session_id;
    playback_.active = false;
    if (!item_id.empty()) {
      try {
        client_.report_stopped(item_id, source, session, ticks);
      } catch (const std::exception& exc) {
        JF_LOG_ERROR("player", "exit_report_stopped_failed", "err", exc.what());
      }
    }
  }
  alive_->store(false);
  try {
    player_.shutdown();
  } catch (const std::exception& exc) {
    JF_LOG_ERROR("player", "shutdown_failed", "err", exc.what());
  }
  {
    std::unique_lock<std::mutex> lock(async_mutex_);
    const bool drained = async_cv_.wait_for(
        lock, std::chrono::milliseconds(constants::kAsyncDrainTimeoutMs),
        [this] { return outstanding_async_.load() == 0; });
    if (!drained) {
      JF_LOG_WARN("app", "async_drain_timeout", "outstanding",
                  static_cast<long long>(outstanding_async_.load()));
    }
  }
  if (!use_system_volume_) {
    settings_.volume = player_.volume();  // in system mode mpv is pinned at 100
  }
  settings_.osc_enabled = player_.osc_enabled();
  try {
    save_settings(settings_);
  } catch (const std::exception& exc) {
    JF_LOG_ERROR("settings", "exit_save_failed", "err", exc.what());
  }
  JF_LOG_INFO("app", "presenter_destroyed");
}

template <typename Fn>
void MainPresenter::run_async(Fn fn) {
  auto alive = alive_;
  outstanding_async_.fetch_add(1);
  std::thread([this, alive, fn = std::move(fn)]() mutable {
    try {
      fn();
    } catch (const std::exception& exc) {
      JF_LOG_ERROR("app", "async_task_failed", "err", exc.what());
      Glib::signal_idle().connect_once(
          [this, alive, msg = std::string(exc.what())] {
            if (!alive->load()) {
              return;
            }
            window_.show_error(msg);
          });
    } catch (...) {
      JF_LOG_ERROR("app", "async_task_failed", "err", "unknown");
    }
    outstanding_async_.fetch_sub(1);
    async_cv_.notify_all();
  }).detach();
}

void MainPresenter::on_video_realize() {
  auto gdk_window = window_.video_area().get_window();
  if (!gdk_window) {
    return;
  }
  if (!GDK_IS_X11_WINDOW(gdk_window->gobj())) {
    window_.show_error(
        "Video embedding requires X11. Launch with ./run.sh "
        "(GDK_BACKEND=x11).");
    return;
  }
  const auto wid =
      static_cast<int64_t>(gdk_x11_window_get_xid(gdk_window->gobj()));
  try {
    player_.attach(wid);
  } catch (const std::exception& exc) {
    window_.show_error(std::string("Failed to start player: ") + exc.what());
  }
}

bool MainPresenter::on_key_press(GdkEventKey* event) {
  if (!event) {
    return false;
  }
  auto* focus = window_.get_focus();
  if (dynamic_cast<Gtk::Entry*>(focus) || dynamic_cast<Gtk::TextView*>(focus)) {
    return false;
  }
  // Transport keys act only while the player is visible, so a paused title
  // kept for Now Playing cannot be resumed or seeked off-screen.
  const bool on_player = window_.current_page() == "player";
  switch (event->keyval) {
    case GDK_KEY_space:
      if (!on_player) {
        return false;
      }
      toggle_pause();
      return true;
    case GDK_KEY_Left:
      if (!on_player) {
        return false;
      }
      if (playback_.active) {
        const double target = std::max(0.0, player_.time_pos() - 10.0);
        player_.seek(target, true);
        session_report_progress(/*force=*/true,
                               api::seconds_to_ticks(target));
      }
      return true;
    case GDK_KEY_Right:
      if (!on_player) {
        return false;
      }
      if (playback_.active) {
        const double dur = player_.duration();
        double target = player_.time_pos() + 10.0;
        if (dur > 0.0) {
          target = std::min(target, dur);
        }
        player_.seek(target, true);
        session_report_progress(/*force=*/true,
                               api::seconds_to_ticks(target));
      }
      return true;
    case GDK_KEY_f:
    case GDK_KEY_F:
      if (!on_player) {
        return false;
      }
      fullscreen_clicked();
      return true;
    case GDK_KEY_Escape:
      if (ui_fullscreen_) {
        apply_fullscreen_ui(false);
        player_.set_fullscreen(false);
        return true;
      }
      break;
    case GDK_KEY_m:
    case GDK_KEY_M:
      mute_toggled(!current_muted());
      return true;
    case GDK_KEY_plus:
    case GDK_KEY_equal:
    case GDK_KEY_KP_Add:
      volume_up();
      return true;
    case GDK_KEY_minus:
    case GDK_KEY_KP_Subtract:
      volume_down();
      return true;
    case GDK_KEY_s:
    case GDK_KEY_S:
      // cycle handled via menu; no-op shortcut placeholder
      return false;
    default:
      break;
  }
  return false;
}

void MainPresenter::try_restore_session() {
  auto session = load_session();
  if (!session) {
    JF_LOG_INFO("auth", "session_missing");
    show_connect();
    return;
  }
  JF_LOG_INFO("auth", "session_restore_begin", "user", session->username,
              "server", session->server_url);
  client_.set_device(session->device);
  client_.set_base_url(session->server_url);
  client_.set_token(session->access_token, session->user_id);
  window_.set_nav_sensitive(true);

  auto alive = alive_;
  run_async([this, alive, username = session->username] {
    auto [info, err] = client_.get_views();
    Glib::signal_idle().connect_once(
        [this, alive, username, info = std::move(info), err]() mutable {
          if (!alive->load()) return;
          if (err) {
            JF_LOG_WARN("auth", "session_restore_failed", "err", err->message);
            clear_session();
            show_connect();
            return;
          }
          views_ = std::move(*info);
          JF_LOG_INFO("auth", "session_restore_ok", "user", username);
          on_authenticated(username);
        });
  });
}

void MainPresenter::show_connect() {
  JF_LOG_INFO("auth", "connect_dialog_shown");
  if (!connect_dialog_) {
    connect_dialog_ = std::make_unique<ConnectDialog>(window_);
    connect_dialog_->set_connect_handler(
        [this](ConnectResult result) { connect_with(std::move(result)); });
  }
  auto session = load_session();
  if (session) {
    connect_dialog_->set_defaults(session->server_url, session->username);
  }
  connect_dialog_->set_error("");
  connect_dialog_->set_busy(false);
  connect_dialog_->present();
}

void MainPresenter::connect_with(ConnectResult result) {
  JF_LOG_INFO("auth", "login_begin", "user", result.username, "server",
              result.server_url);
  connect_dialog_->set_busy(true);
  connect_dialog_->set_error("");

  api::DeviceInfo device;
  if (auto existing = load_session()) {
    device = existing->device;
  } else {
    device.device_id = api::make_device_id();
  }
  device.version = JF_CPP_VERSION;

  auto alive = alive_;
  run_async([this, alive, result = std::move(result), device]() mutable {
    client_.set_device(device);
    client_.set_base_url(result.server_url);
    auto [auth, err] = client_.authenticate(result.username, result.password);
    Glib::signal_idle().connect_once([this, alive, result, device, auth, err]() mutable {
      if (!alive->load()) return;
      connect_dialog_->set_busy(false);
      if (err || !auth) {
        JF_LOG_WARN("auth", "login_failed", "user", result.username, "err",
                    err ? err->message : "Login failed");
        connect_dialog_->set_error(err ? err->message : "Login failed");
        return;
      }
      SessionData session;
      session.server_url = result.server_url;
      session.username = result.username;
      session.access_token = auth->access_token;
      session.user_id = auth->user_id;
      session.device = device;
      save_session(session);
      connect_dialog_->hide();
      JF_LOG_INFO("auth", "login_ok", "user", result.username);
      on_authenticated(result.username);
    });
  });
}

void MainPresenter::on_authenticated(const std::string& username) {
  window_.set_nav_sensitive(true);
  JF_LOG_INFO("auth", "authenticated", "user", username);
  load_views();
  show_home();
}

void MainPresenter::disconnect() {
  JF_LOG_INFO("auth", "disconnect");
  stop_playback();
  clear_session();
  client_.set_token("", "");
  views_.clear();
  detail_stack_.clear();
  window_.clear_library_views();
  window_.set_nav_sensitive(false);
  window_.library().set_items({}, {});
  window_.library().set_heading("Not connected");
  window_.show_page("library");
  show_connect();
}

void MainPresenter::load_views() {
  auto alive = alive_;
  run_async([this, alive] {
    auto [views, err] = client_.get_views();
    Glib::signal_idle().connect_once(
        [this, alive, views = std::move(views), err]() mutable {
          if (!alive->load()) return;
          if (err) {
            JF_LOG_ERROR("nav", "load_failed", "op", "views", "err",
                         err->message, "http", err->http_status);
            window_.show_error(err->message);
            return;
          }
          views_.clear();
          for (auto& v : *views) {
            const auto ct = Glib::ustring(v.collection_type).lowercase();
            // Live TV is intentionally unsupported.
            if (ct == "livetv") {
              continue;
            }
            views_.push_back(std::move(v));
          }
          window_.set_library_views(views_);
          JF_LOG_INFO("nav", "views_loaded", "count",
                      static_cast<long long>(views_.size()));
        });
  });
}

void MainPresenter::show_home() {
  JF_LOG_INFO("nav", "show_home");
  detail_stack_.clear();
  last_page_ = "library";
  window_.show_page("library");
  window_.library().set_heading("Home");
  window_.library().set_status("Loading…");
  auto alive = alive_;
  run_async([this, alive] {
    auto [resume, err1] = client_.get_resume();
    auto [latest, err2] = client_.get_latest("", 24);
    Glib::signal_idle().connect_once([this, alive, resume = std::move(resume),
                                      latest = std::move(latest), err1,
                                      err2]() mutable {
      if (!alive->load()) return;
      if (err1 || err2) {
        JF_LOG_WARN("nav", "load_failed", "op", "home", "resume_err",
                    err1 ? err1->message : "", "latest_err",
                    err2 ? err2->message : "");
      }
      if (err1 && err2) {
        window_.library().set_status(err1->message);
        return;
      }
      std::vector<api::MediaItem> items;
      if (resume) {
        items.insert(items.end(), resume->begin(), resume->end());
      }
      if (latest) {
        for (auto& item : *latest) {
          bool dup = false;
          for (const auto& existing : items) {
            if (existing.id == item.id) {
              dup = true;
              break;
            }
          }
          if (!dup) {
            items.push_back(std::move(item));
          }
        }
      }
      window_.library().set_heading("Continue & Latest");
      window_.library().set_items(items, [this](const api::MediaItem& item) {
        return item.has_primary_image ? client_.image_url(item.id, constants::kLibraryImageRequestWidth)
                                      : std::string{};
      });
    });
  });
}

void MainPresenter::show_library_view(const api::MediaItem& view) {
  JF_LOG_INFO("nav", "show_library", "id", view.id, "name", view.name,
              "collection_type", view.collection_type);
  detail_stack_.clear();
  last_page_ = "library";
  window_.show_page("library");
  window_.library().set_heading(view.name);
  window_.library().set_status("Loading…");

  // Include types based on CollectionType. For boxsets, do NOT pass
  // IncludeItemTypes=BoxSet with ParentId — Jellyfin then returns other
  // CollectionFolders (Movies/Shows/…) instead of actual BoxSet items.
  // Listing children of the Collections view with no type filter is correct.
  std::string include_types;
  const auto ct = Glib::ustring(view.collection_type).lowercase();
  if (ct == "movies") {
    include_types = "Movie";
  } else if (ct == "tvshows") {
    include_types = "Series";
  } else if (ct == "boxsets") {
    include_types = "";
  }

  const std::string parent = view.id;
  const std::string heading = view.name;
  auto alive = alive_;
  run_async([this, alive, parent, include_types, heading] {
    auto [items, err] = client_.get_items(parent, include_types, 0, 500);
    Glib::signal_idle().connect_once(
        [this, alive, heading, items = std::move(items), err]() mutable {
          if (!alive->load()) return;
          if (err) {
            JF_LOG_WARN("nav", "load_failed", "op", "library", "name", heading,
                        "err", err->message, "http", err->http_status);
            window_.library().set_status(err->message);
            return;
          }
          window_.library().set_heading(heading);
          window_.library().set_items(*items, [this](const api::MediaItem& item) {
            return item.has_primary_image ? client_.image_url(item.id, constants::kLibraryImageRequestWidth)
                                          : std::string{};
          });
        });
  });
}

void MainPresenter::search(const std::string& query) {
  if (query.empty()) {
    return;
  }
  JF_LOG_INFO("nav", "search", "query", query);
  detail_stack_.clear();
  last_page_ = "library";
  window_.show_page("library");
  window_.library().set_heading("Search: " + query);
  window_.library().set_status("Searching…");
  auto alive = alive_;
  run_async([this, alive, query] {
    auto [items, err] = client_.search(query);
    Glib::signal_idle().connect_once(
        [this, alive, items = std::move(items), err]() mutable {
          if (!alive->load()) return;
          if (err) {
            JF_LOG_WARN("nav", "load_failed", "op", "search", "err",
                        err->message, "http", err->http_status);
            window_.library().set_status(err->message);
            return;
          }
          JF_LOG_INFO("nav", "search_results", "count",
                      static_cast<long long>(items->size()));
          window_.library().set_items(*items, [this](const api::MediaItem& item) {
            return item.has_primary_image ? client_.image_url(item.id, constants::kLibraryImageRequestWidth)
                                          : std::string{};
          });
        });
  });
}

void MainPresenter::push_detail_frame() {
  const auto& cur = window_.detail().current_item();
  if (cur.id.empty() && cur.name.empty()) {
    return;
  }
  DetailFrame frame;
  frame.item = cur;
  frame.children = window_.detail().children();
  frame.children_heading = window_.detail().children_heading_text();
  detail_stack_.push_back(std::move(frame));
  JF_LOG_INFO("nav", "detail_push", "id", cur.id, "name", cur.name, "depth",
              static_cast<long long>(detail_stack_.size()));
}

void MainPresenter::navigate_back() {
  if (!detail_stack_.empty()) {
    DetailFrame frame = std::move(detail_stack_.back());
    detail_stack_.pop_back();
    JF_LOG_INFO("nav", "detail_pop", "id", frame.item.id, "name", frame.item.name,
                "depth", static_cast<long long>(detail_stack_.size()));
    window_.show_page("detail");
    window_.detail().set_item(
        frame.item,
        client_.image_url(frame.item.id, constants::kDetailImageRequestWidth));
    window_.detail().set_children(
        frame.children, frame.children_heading,
        [this](const api::MediaItem& it) { return library_image_url(it); });
    return;
  }
  JF_LOG_INFO("nav", "detail_back_to", "page", last_page_);
  window_.show_page(last_page_);
}

std::string MainPresenter::library_image_url(const api::MediaItem& item) const {
  return item.has_primary_image
             ? client_.image_url(item.id, constants::kLibraryImageRequestWidth)
             : std::string{};
}

void MainPresenter::open_item(const api::MediaItem& item_ref, bool push_current) {
  // Copy immediately: callers often pass a reference into detail child_items_,
  // which set_children() clears below (UAF → garbage ids → bad episode URLs).
  const api::MediaItem item = item_ref;
  if (push_current) {
    push_detail_frame();
  } else {
    detail_stack_.clear();
  }
  JF_LOG_INFO("nav", "open_item", "id", item.id, "name", item.name, "type",
              item.type, "series_id", item.series_id, "push", push_current);
  if (item.type == "Movie" || item.type == "Episode" || item.type == "Video") {
    window_.show_page("detail");
    window_.detail().set_item(item, client_.image_url(item.id, constants::kDetailImageRequestWidth));
    window_.detail().set_children({}, "");
    return;
  }

  window_.show_page("detail");
  window_.detail().set_item(item, client_.image_url(item.id, constants::kDetailImageRequestWidth));
  window_.detail().set_children({}, "Loading…");

  auto alive = alive_;
  auto image_url = [this](const api::MediaItem& it) {
    return library_image_url(it);
  };
  if (item.type == "Series") {
    run_async([this, alive, series = item, image_url] {
      auto [seasons, err] = client_.get_seasons(series.id);
      Glib::signal_idle().connect_once(
          [this, alive, seasons = std::move(seasons), err, image_url]() mutable {
            if (!alive->load()) return;
            if (err) {
              JF_LOG_ERROR("nav", "load_failed", "op", "seasons", "err",
                           err->message, "http", err->http_status);
              window_.show_error(err->message);
              return;
            }
            window_.detail().set_children(*seasons, "Seasons", image_url);
          });
    });
    return;
  }

  if (item.type == "Season") {
    run_async([this, alive, season = item, image_url] {
      // Use season id as ParentId when SeriesId is absent (common on season
      // DTOs); get_episodes handles that fallback.
      JF_LOG_INFO("nav", "load_episodes", "season_id", season.id, "series_id",
                  season.series_id);
      auto [eps, err] = client_.get_episodes(season.series_id, season.id);
      Glib::signal_idle().connect_once(
          [this, alive, eps = std::move(eps), err, image_url]() mutable {
            if (!alive->load()) return;
            if (err) {
              JF_LOG_ERROR("nav", "load_failed", "op", "episodes", "err",
                           err->message, "http", err->http_status);
              window_.show_error(err->message);
              return;
            }
            window_.detail().set_children(*eps, "Episodes", image_url);
          });
    });
    return;
  }

  if (item.type == "BoxSet") {
    run_async([this, alive, box = item, image_url] {
      auto [items, err] = client_.get_items(box.id, "", 0, 200);
      Glib::signal_idle().connect_once(
          [this, alive, box, items = std::move(items), err,
           image_url]() mutable {
            if (!alive->load()) return;
            if (err) {
              JF_LOG_ERROR("nav", "load_failed", "op", "collection", "item_id",
                           box.id, "err", err->message, "http", err->http_status);
              window_.show_error(err->message);
              return;
            }
            window_.detail().set_children(*items, "In collection", image_url);
          });
    });
    return;
  }

  // Folder / CollectionFolder / other containers
  run_async([this, alive, parent = item] {
    auto [items, err] = client_.get_items(parent.id);
    Glib::signal_idle().connect_once([this, alive, parent, items = std::move(items),
                                      err]() mutable {
      if (!alive->load()) return;
      if (err) {
        JF_LOG_ERROR("nav", "load_failed", "op", "folder", "item_id", parent.id,
                     "err", err->message, "http", err->http_status);
        window_.show_error(err->message);
        return;
      }
      window_.show_page("library");
      last_page_ = "library";
      window_.library().set_heading(parent.name);
      window_.library().set_items(
          *items, [this](const api::MediaItem& it) { return library_image_url(it); });
    });
  });
}

void MainPresenter::confirm_and_play(const api::MediaItem& item) {
  const int64_t kResumeThresholdTicks = constants::kResumeThresholdTicks;
  const int64_t pos = item.user_data.playback_position_ticks;
  if (pos <= kResumeThresholdTicks) {
    JF_LOG_INFO("player", "play_confirm", "item_id", item.id, "resume", false);
    play_item(item, false);
    return;
  }

  Gtk::MessageDialog dialog(
      window_,
      "Resume \"" + item.name + "\" from " + api::ticks_to_hms(pos) +
          ", or start from the beginning?",
      false, Gtk::MESSAGE_QUESTION, Gtk::BUTTONS_NONE, true);
  dialog.set_title("Resume playback?");
  dialog.add_button("Cancel", Gtk::RESPONSE_CANCEL);
  dialog.add_button("Start over", Gtk::RESPONSE_NO);
  dialog.add_button("Resume", Gtk::RESPONSE_YES);
  dialog.set_default_response(Gtk::RESPONSE_YES);

  const int response = dialog.run();
  if (response == Gtk::RESPONSE_YES) {
    JF_LOG_INFO("player", "play_confirm", "item_id", item.id, "resume", true);
    play_item(item, true);
  } else if (response == Gtk::RESPONSE_NO) {
    JF_LOG_INFO("player", "play_confirm", "item_id", item.id, "resume", false);
    play_item(item, false);
  } else {
    JF_LOG_INFO("player", "play_confirm_cancelled", "item_id", item.id);
  }
}

void MainPresenter::play_item(const api::MediaItem& item, bool resume) {
  // Invalidate in-flight callbacks, then tear down any prior title so controls
  // never show mixed state from the previous movie.
  const std::uint64_t gen = ++playback_gen_;
  reset_player_session();
  play_pending_ = true;

  const int64_t start_ticks =
      resume ? item.user_data.playback_position_ticks : 0;

  window_.controls().set_title(item.name);
  window_.set_quality(settings_.max_bitrate_bps);
  window_.show_page("player");

  const int quality = settings_.max_bitrate_bps;
  auto alive = alive_;
  run_async([this, alive, item, start_ticks, quality, gen] {
    auto [info, err] =
        client_.get_playback_info(item.id, start_ticks, quality);
    Glib::signal_idle().connect_once(
        [this, alive, item, start_ticks, quality, gen, info = std::move(info),
         err]() mutable {
          if (!alive->load() || gen != playback_gen_.load()) {
            return;
          }
          play_pending_ = false;
          if (err || !info || info->media_sources.empty()) {
            JF_LOG_ERROR("player", "playback_info_failed", "item_id", item.id,
                         "err", err ? err->message : "no media sources",
                         "http", err ? err->http_status : 0L);
            window_.show_error(err ? err->message
                                   : "No playable media source");
            window_.show_page("detail");
            return;
          }
          std::string url = client_.resolve_stream_url(item.id, *info);
          if (url.empty()) {
            JF_LOG_ERROR("player", "stream_url_unresolved", "item_id", item.id);
            window_.show_error("Could not resolve a playable stream URL");
            window_.show_page("detail");
            return;
          }
          if (gen != playback_gen_.load()) {
            return;
          }
          const double start_sec = api::ticks_to_seconds(start_ticks);
          const auto& src = info->media_sources.front();
          // Same precedence as Client::resolve_stream_url.
          const char* method = !src.direct_stream_url.empty() ? "direct_stream"
                               : !src.transcoding_url.empty() ? "transcode"
                                                              : "static";
          // Never log `url`: it carries api_key.
          JF_LOG_INFO("player", "play_start", "item_id", item.id, "name",
                      item.name, "type", item.type, "quality",
                      quality_label(quality), "method", method, "container",
                      src.container, "start_s", start_sec, "resume",
                      start_sec > 0.5);
          playback_.item = item;
          if (start_ticks > 0) {
            playback_.item.user_data.playback_position_ticks = start_ticks;
          }
          playback_.media_source_id = info->media_sources.front().id;
          playback_.play_session_id = info->play_session_id;
          playback_.media_streams = info->media_sources.front().media_streams;
          playback_.selected_subtitle_index = -1;
          playback_.last_reported_ticks = -1;
          playback_.last_reported_paused = false;
          playback_.active = true;
          window_.set_now_playing(item.name);

          // Stream URL carries api_key. Do not set MediaBrowser Authorization
          // on mpv — commas in that header break http-header-fields parsing
          // and Jellyfin returns HTTP 400.
          window_.set_tracks({});
          window_.set_subtitle_streams(playback_.media_streams);
          window_.set_quality(quality);
          // Fresh clock for this title (resume start reflected after load).
          window_.controls().set_time(start_sec > 0 ? start_sec : 0.0, 0.0);
          player_.set_http_headers({});
          player_.play(url, start_sec);
          window_.controls().set_playing(true);
          session_report_playing(start_ticks);
          // Softsubs are often External — attach after demuxer is ready.
          Glib::signal_timeout().connect(
              [this, alive, gen] {
                if (!alive->load() || !playback_.active ||
                    gen != playback_gen_.load()) {
                  return false;
                }
                load_jellyfin_subtitles();
                player_.refresh_tracks();
                return false;
              },
              constants::kSubtitleAttachDelayMs);
        });
  });
}

void MainPresenter::set_quality(int max_bitrate_bps) {
  if (settings_.max_bitrate_bps == max_bitrate_bps) {
    return;
  }
  settings_.max_bitrate_bps = max_bitrate_bps;
  save_settings(settings_);
  window_.set_quality(max_bitrate_bps);
  JF_LOG_INFO("player", "quality_changed", "quality",
              quality_label(max_bitrate_bps), "bps", max_bitrate_bps);

  // Restart current item at the current position with the new bitrate budget.
  if (playback_.active && !playback_.item.id.empty()) {
    api::MediaItem item = playback_.item;
    const int64_t ticks = capture_position_ticks();
    item.user_data.playback_position_ticks = ticks;
    play_item(item, true);
  }
}

void MainPresenter::show_quality_dialog() {
  Gtk::Dialog dialog("Playback quality", window_, true);
  dialog.set_default_size(360, 120);
  dialog.add_button("Cancel", Gtk::RESPONSE_CANCEL);
  dialog.add_button("OK", Gtk::RESPONSE_OK);

  auto* content = dialog.get_content_area();
  content->set_spacing(8);
  content->set_border_width(12);
  content->pack_start(*Gtk::manage(new Gtk::Label(
      "Maximum streaming bitrate (Auto prefers Direct Play):")));

  Gtk::ComboBoxText combo;
  int active = 0;
  const auto& presets = quality_presets();
  for (size_t i = 0; i < presets.size(); ++i) {
    combo.append(std::to_string(presets[i].max_bitrate_bps), presets[i].label);
    if (presets[i].max_bitrate_bps == settings_.max_bitrate_bps) {
      active = static_cast<int>(i);
    }
  }
  combo.set_active(active);
  content->pack_start(combo, Gtk::PACK_SHRINK);
  dialog.show_all_children();

  if (dialog.run() == Gtk::RESPONSE_OK) {
    try {
      set_quality(std::stoi(combo.get_active_id()));
    } catch (...) {
      set_quality(0);
    }
  }
}

int64_t MainPresenter::capture_position_ticks() {
  const int64_t ticks = api::seconds_to_ticks(player_.time_pos());
  if (ticks >= 0) {
    playback_.item.user_data.playback_position_ticks = ticks;
  }
  return ticks;
}

void MainPresenter::session_report_playing(int64_t position_ticks) {
  if (playback_.item.id.empty()) {
    return;
  }
  playback_.last_reported_ticks = position_ticks;
  playback_.last_reported_paused = false;
  const auto item_id = playback_.item.id;
  const auto source = playback_.media_source_id;
  const auto session = playback_.play_session_id;
  run_async([this, item_id, source, session, position_ticks] {
    client_.report_playing(item_id, source, session, position_ticks);
  });
}

void MainPresenter::session_report_progress(
    bool force, std::optional<int64_t> position_ticks) {
  if (!playback_.active || playback_.item.id.empty()) {
    return;
  }
  const int64_t ticks =
      position_ticks ? *position_ticks : capture_position_ticks();
  if (position_ticks) {
    playback_.item.user_data.playback_position_ticks = ticks;
  }
  const bool paused = player_.paused();
  if (!force) {
    const int64_t delta =
        ticks > playback_.last_reported_ticks
            ? ticks - playback_.last_reported_ticks
            : playback_.last_reported_ticks - ticks;
    if (paused == playback_.last_reported_paused &&
        delta < constants::kProgressMinDeltaTicks) {
      return;
    }
  }
  playback_.last_reported_ticks = ticks;
  playback_.last_reported_paused = paused;
  const auto item_id = playback_.item.id;
  const auto source = playback_.media_source_id;
  const auto session = playback_.play_session_id;
  run_async([this, item_id, source, session, ticks, paused] {
    client_.report_progress(item_id, source, session, ticks, paused);
  });
}

void MainPresenter::session_report_stopped(int64_t position_ticks) {
  if (playback_.item.id.empty()) {
    return;
  }
  playback_.last_reported_ticks = position_ticks;
  const auto item_id = playback_.item.id;
  const auto source = playback_.media_source_id;
  const auto session = playback_.play_session_id;
  run_async([this, item_id, source, session, position_ticks] {
    client_.report_stopped(item_id, source, session, position_ticks);
  });
}

void MainPresenter::toggle_pause() {
  if (!playback_.active) {
    // No retained title after leave/stop — play only starts from detail/library.
    return;
  }
  JF_LOG_INFO("player", "toggle_pause", "item_id", playback_.item.id);
  player_.toggle_pause();
}

void MainPresenter::reset_player_session() {
  if (playback_.active) {
    session_report_stopped(capture_position_ticks());
  }
  playback_ = PlaybackState{};
  play_pending_ = false;
  window_.set_now_playing("");
  pending_time_pos_.store(0.0);
  pending_time_dur_.store(0.0);
  time_ui_pending_.store(false);
  player_.stop();
  window_.controls().reset();
  window_.set_tracks({});
  window_.set_subtitle_streams({});
}

void MainPresenter::stop_playback() {
  JF_LOG_INFO("player", "stop_playback", "item_id", playback_.item.id,
              "pos_s", player_.time_pos());
  ++playback_gen_;
  reset_player_session();
  if (ui_fullscreen_) {
    apply_fullscreen_ui(false);
    player_.set_fullscreen(false);
  }
}

void MainPresenter::show_now_playing() {
  if (!playback_.active) {
    window_.set_now_playing("");  // stale button; nothing to return to
    return;
  }
  JF_LOG_INFO("nav", "now_playing", "item_id", playback_.item.id, "name",
              playback_.item.name, "pos_s", player_.time_pos(), "paused",
              player_.paused());
  window_.show_page("player");
  // The video window was unmapped while hidden; have mpv redraw/refit it.
  player_.notify_resize();
}

void MainPresenter::on_player_left() {
  if (ui_fullscreen_) {
    apply_fullscreen_ui(false);
    player_.set_fullscreen(false);
  }
  if (playback_.active) {
    JF_LOG_INFO("player", "paused_on_leave", "item_id", playback_.item.id,
                "pos_s", player_.time_pos(), "was_paused", player_.paused());
    if (!player_.paused()) {
      player_.pause(true);
    }
    return;
  }
  if (play_pending_) {
    // Left before the stream resolved: cancel instead of starting playback
    // on a page the user can no longer see.
    JF_LOG_INFO("player", "play_cancelled_on_leave");
    stop_playback();
    return;
  }
  // Nothing loaded: make sure no stale title, time or tracks remain.
  ++playback_gen_;
  reset_player_session();
}

void MainPresenter::seek_fraction(double fraction) {
  if (!playback_.active) {
    return;
  }
  const double dur = player_.duration();
  if (dur <= 0) {
    return;
  }
  const double target = fraction * dur;
  JF_LOG_INFO("player", "seek", "item_id", playback_.item.id, "pos_s", target,
              "fraction", fraction);
  player_.seek(target, true);
  // Report the seek target (mpv time-pos lags the async command).
  session_report_progress(/*force=*/true, api::seconds_to_ticks(target));
}

int MainPresenter::current_volume() const {
  return use_system_volume_ ? system_percent_ : player_.volume();
}

bool MainPresenter::current_muted() const {
  return use_system_volume_ ? system_muted_ : player_.muted();
}

void MainPresenter::apply_volume(int volume) {
  volume = std::clamp(volume, 0, 100);
  last_local_volume_change_ = std::chrono::steady_clock::now();
  if (use_system_volume_) {
    system_percent_ = volume;
    system_volume_.set_volume(volume);
    if (system_muted_ && volume > 0) {
      system_muted_ = false;  // raising the volume unmutes
      system_volume_.set_muted(false);
    }
  } else {
    player_.set_volume(volume);
    if (player_.muted() && volume > 0) {
      player_.set_mute(false);
    }
  }
  sync_volume_ui();
}

void MainPresenter::volume_up() {
  apply_volume(current_volume() + 5);
  JF_LOG_INFO("player", "volume_up", "volume", current_volume(), "system",
              use_system_volume_);
  if (!use_system_volume_) {
    settings_.volume = player_.volume();
    save_settings(settings_);
  }
}

void MainPresenter::volume_down() {
  apply_volume(current_volume() - 5);
  JF_LOG_INFO("player", "volume_down", "volume", current_volume(), "system",
              use_system_volume_);
  if (!use_system_volume_) {
    settings_.volume = player_.volume();
    save_settings(settings_);
  }
}

void MainPresenter::volume_changed(int volume) {
  apply_volume(volume);
  // The slider fires continuously while dragging: log (+ save) once it settles.
  volume_save_conn_.disconnect();
  volume_save_conn_ = Glib::signal_timeout().connect(
      [this] {
        JF_LOG_INFO("player", "volume_set", "volume", current_volume(),
                    "muted", current_muted(), "system", use_system_volume_);
        if (!use_system_volume_) {
          settings_.volume = player_.volume();
          save_settings(settings_);
        }
        return false;
      },
      400);
}

void MainPresenter::mute_toggled(bool muted) {
  JF_LOG_INFO("player", "mute_toggle", "muted", muted, "system",
              use_system_volume_);
  last_local_volume_change_ = std::chrono::steady_clock::now();
  if (use_system_volume_) {
    system_muted_ = muted;
    system_volume_.set_muted(muted);
  } else {
    player_.set_mute(muted);
  }
  sync_volume_ui();
}

void MainPresenter::on_system_volume(int percent, bool muted) {
  if (!use_system_volume_) {
    // First report: hand volume to the system mixer; mpv passes through.
    use_system_volume_ = true;
    player_.set_volume(100);
    player_.set_mute(false);
    JF_LOG_INFO("audio", "system_volume_active", "volume", percent, "muted",
                muted);
  } else if (std::chrono::steady_clock::now() - last_local_volume_change_ <
             std::chrono::milliseconds(300)) {
    // Echo of our own change (possibly an older step while dragging):
    // ignore so the slider does not jump back under the pointer.
    return;
  }
  system_percent_ = std::clamp(percent, 0, 100);
  system_muted_ = muted;
  sync_volume_ui();
}

void MainPresenter::sync_volume_ui() {
  window_.controls().set_volume(current_volume(), current_muted());
  window_.set_muted(current_muted());
}

void MainPresenter::osc_toggled(bool enabled) {
  JF_LOG_INFO("player", "osc_toggle", "enabled", enabled);
  player_.set_osc_enabled(enabled);
  settings_.osc_enabled = enabled;
  save_settings(settings_);
  window_.set_osc_active(enabled);
}

void MainPresenter::fullscreen_clicked() {
  const bool next = !ui_fullscreen_;
  JF_LOG_INFO("player", "fullscreen_toggle", "enabled", next);
  apply_fullscreen_ui(next);
  player_.set_fullscreen(next);
}

void MainPresenter::apply_fullscreen_ui(bool enabled) {
  ui_fullscreen_ = enabled;
  window_.set_chrome_visible(!enabled);
  window_.set_fullscreen_icon(enabled);
  window_.set_pointer_autohide(enabled);
  if (enabled) {
    window_.fullscreen();
  } else {
    window_.unfullscreen();
  }
}

void MainPresenter::select_audio(int id) {
  JF_LOG_INFO("player", "select_audio", "track_id", id);
  player_.set_aid(id);
  player_.refresh_tracks();
}

void MainPresenter::load_jellyfin_subtitles() {
  if (!playback_.active) {
    return;
  }
  int loaded = 0;
  for (const auto& stream : playback_.media_streams) {
    if (stream.type != "Subtitle") {
      continue;
    }
    // Embedded tracks stay in the container for Direct Play. External / text
    // deliveries need an explicit sub-add against Jellyfin's subtitle endpoint.
    const bool needs_fetch =
        stream.is_external || stream.is_text_subtitle ||
        stream.delivery_method == "External" || !stream.delivery_url.empty();
    if (!needs_fetch) {
      continue;
    }
    const std::string url = client_.subtitle_stream_url(
        playback_.item.id, playback_.media_source_id, stream);
    if (url.empty()) {
      continue;
    }
    std::string title = stream.display_title;
    if (title.empty()) {
      title = !stream.language.empty()
                  ? stream.language
                  : ("Subtitle " + std::to_string(stream.index));
    }
    player_.add_subtitle(url, title, /*select=*/false);
    ++loaded;
  }
  if (loaded > 0) {
    JF_LOG_INFO("player", "subtitles_queued", "count", loaded);
  }
}

void MainPresenter::select_subtitle_stream(int stream_index) {
  if (!playback_.active) {
    return;
  }
  JF_LOG_INFO("player", "select_subtitle", "stream_index", stream_index);
  if (stream_index < 0) {
    player_.set_sid(0);
    playback_.selected_subtitle_index = -1;
    window_.set_selected_subtitle(-1);
    return;
  }

  const api::MediaStream* chosen = nullptr;
  for (const auto& stream : playback_.media_streams) {
    if (stream.type == "Subtitle" && stream.index == stream_index) {
      chosen = &stream;
      break;
    }
  }
  if (!chosen) {
    return;
  }

  const std::string url = client_.subtitle_stream_url(
      playback_.item.id, playback_.media_source_id, *chosen);
  std::string title = chosen->display_title;
  if (title.empty()) {
    title = !chosen->language.empty()
                ? chosen->language
                : ("Subtitle " + std::to_string(chosen->index));
  }

  if (!url.empty()) {
    // Always sub-add+select so External and converted tracks work even when
    // the stream was not yet attached.
    player_.add_subtitle(url, title, /*select=*/true);
  } else {
    // Fall back to matching an in-container track by title/lang after refresh.
    player_.refresh_tracks();
  }
  playback_.selected_subtitle_index = stream_index;
  window_.set_selected_subtitle(stream_index);
}

}  // namespace jf
