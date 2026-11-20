#include "view/dialogs.hpp"

#include "infra/app_icon.hpp"
#include "infra/logging.hpp"

#ifndef JF_CPP_VERSION
#define JF_CPP_VERSION "0.1.0"
#endif

namespace jf {

void show_about_dialog(Gtk::Window& parent) {
  Gtk::AboutDialog dialog;
  dialog.set_transient_for(parent);
  dialog.set_program_name("Jellyfin (C++)");
  dialog.set_version(JF_CPP_VERSION);
  dialog.set_comments("Native GTK 3 Jellyfin client with libmpv playback.");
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

}  // namespace jf
