#pragma once

#include <filesystem>

namespace jf {

namespace fs = std::filesystem;

struct Paths {
  static fs::path config_dir();
  static fs::path state_dir();
  static fs::path cache_dir();
  static fs::path image_cache_dir();
  static fs::path settings_file();
  static fs::path session_file();
  /** Primary application log (structured INFO/WARN/ERROR). */
  static fs::path log_file();
  /** @deprecated alias for log_file(). */
  static fs::path error_log_file();

  /** Create directory (and parents) if missing; returns false on failure. */
  static bool ensure_dir(const fs::path& dir);
};

}  // namespace jf
