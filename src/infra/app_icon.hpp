#pragma once

#include <gtkmm.h>

namespace jf {

Glib::RefPtr<Gdk::Pixbuf> load_app_icon(int size);
void apply_app_icon();

}  // namespace jf
