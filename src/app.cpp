/**
 * @file app.cpp
 * @brief Gtk::Application lifecycle (startup theme/icon, activate main window).
 */
#include "app.hpp"

#include "infra/app_icon.hpp"
#include "infra/logging.hpp"
#include "infra/theme.hpp"
#include "view/main_window.hpp"

namespace jf {

JellyfinApplication::JellyfinApplication()
    : Gtk::Application(kAppId, Gio::APPLICATION_FLAGS_NONE) {}

void JellyfinApplication::on_startup() {
  Gtk::Application::on_startup();
  JF_LOG_INFO("app", "startup");
  // Exceptions escaping a GTK signal handler: log, then rethrow so glibmm's
  // default handling (abort) is unchanged and the crash handler fires.
  Glib::add_exception_handler([] {
    try {
      throw;
    } catch (const Glib::Error& exc) {
      JF_LOG_ERROR("app", "gtk_callback_exception", "err", exc.what().raw());
      throw;
    } catch (const std::exception& exc) {
      JF_LOG_ERROR("app", "gtk_callback_exception", "err", exc.what());
      throw;
    } catch (...) {
      JF_LOG_ERROR("app", "gtk_callback_exception", "err", "unknown");
      throw;
    }
  });
  init_color_scheme();
  apply_app_icon();
}

void JellyfinApplication::on_activate() {
  if (!window_) {
    // Re-apply after GTK is fully up so Adwaita picks up dark/light correctly.
    refresh_color_scheme();
    window_ = std::make_unique<MainWindow>();
    add_window(*window_);
    window_->show_all();
    JF_LOG_INFO("app", "main_window_ready");
  }
  window_->present();
}

int run_app(int argc, char** argv) {
  JellyfinApplication app;
  return app.run(argc, argv);
}

}  // namespace jf
