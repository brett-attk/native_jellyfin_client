/**
 * @file theme.hpp
 * @brief Follow the desktop light/dark preference (GTK / Adwaita).
 */
#pragma once

namespace jf {

/** Apply system light/dark preference and watch for changes. */
void init_color_scheme();

/** Re-read system preference (e.g. after the main window is created). */
void refresh_color_scheme();

}  // namespace jf

