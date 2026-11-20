/**
 * @file app.hpp
 * @brief GTK application entry: JellyfinApplication and run_app().
 *
 * Owns the single MainWindow for the process lifetime and applies theme /
 * app-icon setup during startup.
 */
#pragma once

#include <memory>

#include <gtkmm.h>

namespace jf {

class MainWindow;

/** Gtk::Application subclass (application id: com.project.jellyfin.cpp). */
class JellyfinApplication : public Gtk::Application {
 public:
  static constexpr const char* kAppId = "com.project.jellyfin.cpp";

  JellyfinApplication();

 protected:
  /** Theme + icon init before windows exist. */
  void on_startup() override;
  /** Create and present the main window on first activate. */
  void on_activate() override;

 private:
  std::unique_ptr<MainWindow> window_;
};

/** Construct the application and enter the GTK main loop. */
int run_app(int argc, char** argv);

}  // namespace jf
