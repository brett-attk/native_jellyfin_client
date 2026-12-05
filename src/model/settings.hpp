/**
 * @file settings.hpp
 * @brief Persisted playback preferences (volume, OSC, quality).
 *
 * Stored as JSON at Paths::settings_file().
 */
#pragma once

namespace jf {

struct AppSettings {
  /** mpv on-screen controller visibility (off by default; Settings menu). */
  bool osc_enabled = false;
  /** Player volume 0–100. */
  int volume = 80;
  /** 0 = Auto / Direct Play preferred; otherwise max stream bitrate in bps. */
  int max_bitrate_bps = 0;
};

AppSettings load_settings();
void save_settings(const AppSettings& settings);

}  // namespace jf
