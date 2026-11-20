/**
 * @file paths.hpp
 * @brief XDG-based filesystem locations for config, state, cache, and logs.
 *
 * Resolves under $XDG_*_HOME when set, otherwise the usual ~/.config,
 * ~/.local/state, and ~/.cache layouts with an app suffix of jellyfin-cpp.
 */
#pragma once

#include <filesystem>

namespace jf {

namespace fs = std::filesystem;

/** Well-known paths for this application (no I/O beyond getenv). */
struct Paths {
  /** ~/.config/jellyfin-cpp (or $XDG_CONFIG_HOME/jellyfin-cpp). */
  static fs::path config_dir();
  /** ~/.local/state/jellyfin-cpp (or $XDG_STATE_HOME/jellyfin-cpp). */
  static fs::path state_dir();
  /** ~/.cache/jellyfin-cpp (or $XDG_CACHE_HOME/jellyfin-cpp). */
  static fs::path cache_dir();
  /** Disk cache for downloaded primary images. */
  static fs::path image_cache_dir();
  /** Persisted UI / playback settings (JSON). */
  static fs::path settings_file();
  /** Persisted server session (URL, token, device) (JSON). */
  static fs::path session_file();
  /** Structured application log (app.log). */
  static fs::path log_file();

  /** Create directory (and parents) if missing; returns false on failure. */
  static bool ensure_dir(const fs::path& dir);
};

}  // namespace jf

