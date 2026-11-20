/**
 * @file app_icon.hpp
 * @brief Load bundled app icons and apply them to the GTK application.
 */
#pragma once

#include <gtkmm.h>

namespace jf {

/** Load jellyfin-cpp-{size}.png from JF_CPP_ICON_DIR (or fallbacks). */
Glib::RefPtr<Gdk::Pixbuf> load_app_icon(int size);

/** Set default window / about-dialog icon from bundled assets. */
void apply_app_icon();

}  // namespace jf
