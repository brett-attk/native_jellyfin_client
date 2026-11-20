#pragma once

#include <string>

#include <gtkmm.h>

namespace jf {

void show_about_dialog(Gtk::Window& parent);
void show_error_dialog(Gtk::Window& parent, const std::string& message);

}  // namespace jf
