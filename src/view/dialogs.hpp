/**
 * @file dialogs.hpp
 * @brief Small modal helpers: About, error, and open-log-file.
 */
#pragma once

#include <string>

#include <gtkmm.h>

namespace jf {

void show_about_dialog(Gtk::Window& parent);
void show_error_dialog(Gtk::Window& parent, const std::string& message);
/** Open the application log in the desktop default handler (editor / viewer). */
void open_log_file(Gtk::Window& parent);

}  // namespace jf
