/**
 * @file dialogs.cpp
 * @brief About, error, and open-log-file dialogs.
 */
#include "view/dialogs.hpp"

#include "infra/app_icon.hpp"
#include "infra/logging.hpp"

#include <filesystem>
#include <fstream>

#ifndef JF_CPP_VERSION
#define JF_CPP_VERSION "0.1.0"
#endif

namespace jf {

namespace fs = std::filesystem;

void show_about_dialog(Gtk::Window& parent) {
  Gtk::AboutDialog dialog;
  dialog.set_transient_for(parent);
  dialog.set_program_name("Native Linux Jellyfin Client");
  dialog.set_version(JF_CPP_VERSION);
  dialog.set_comments("GTK 3 + libmpv desktop client for Jellyfin.");
  dialog.set_license_type(Gtk::LICENSE_MIT_X11);
  dialog.set_website("https://jellyfin.org");
  dialog.set_website_label("Jellyfin");
  if (auto icon = load_app_icon(128)) {
    dialog.set_logo(icon);
  }
  dialog.run();
}

void show_error_dialog(Gtk::Window& parent, const std::string& message) {
  JF_LOG_ERROR("ui", "error_dialog", "text", message);
  Gtk::MessageDialog dialog(parent, message, false, Gtk::MESSAGE_ERROR,
                            Gtk::BUTTONS_OK, true);
  dialog.set_title("Error");
  dialog.run();
}

void open_log_file(Gtk::Window& parent) {
  const fs::path path = log_path();
  JF_LOG_INFO("ui", "open_log_file", "path", path.string());
  try {
    if (path.has_parent_path()) {
      fs::create_directories(path.parent_path());
    }
    if (!fs::exists(path)) {
      std::ofstream touch(path);
      (void)touch;
    }
  } catch (const std::exception& ex) {
    show_error_dialog(parent,
                      std::string("Could not prepare log file:\n") + ex.what());
    return;
  }

  const Glib::ustring uri = Glib::filename_to_uri(path.string());
  GError* error = nullptr;
  if (!gtk_show_uri_on_window(parent.gobj(), uri.c_str(),
                              gtk_get_current_event_time(), &error)) {
    const std::string msg =
        error && error->message ? error->message : "Unknown error";
    if (error) {
      g_error_free(error);
    }
    show_error_dialog(parent, "Could not open log file:\n" + msg + "\n\n" +
                                  path.string());
  }
}

}  // namespace jf
