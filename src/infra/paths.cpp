/**
 * @file paths.cpp
 * @brief Resolve XDG config / state / cache paths for jellyfin-cpp.
 */
#include "infra/paths.hpp"

#include <cstdlib>
#include <system_error>

namespace jf {
namespace {

fs::path xdg_home(const char* env_key, const fs::path& fallback_rel) {
  if (const char* value = std::getenv(env_key)) {
    if (value[0] != '\0') {
      return fs::path(value) / "jellyfin-cpp";
    }
  }
  const char* home = std::getenv("HOME");
  fs::path base = home ? fs::path(home) : fs::path(".");
  return base / fallback_rel / "jellyfin-cpp";
}

}  // namespace

fs::path Paths::config_dir() {
  return xdg_home("XDG_CONFIG_HOME", ".config");
}

fs::path Paths::state_dir() {
  return xdg_home("XDG_STATE_HOME", ".local/state");
}

fs::path Paths::cache_dir() {
  return xdg_home("XDG_CACHE_HOME", ".cache");
}

fs::path Paths::image_cache_dir() {
  return cache_dir() / "images";
}

bool Paths::ensure_dir(const fs::path& dir) {
  if (dir.empty()) {
    return false;
  }
  std::error_code ec;
  if (fs::exists(dir, ec) && fs::is_directory(dir, ec)) {
    return true;
  }
  fs::create_directories(dir, ec);
  return !ec;
}

fs::path Paths::settings_file() {
  return config_dir() / "settings.json";
}

fs::path Paths::session_file() {
  return config_dir() / "session.json";
}

fs::path Paths::log_file() {
  return state_dir() / "app.log";
}

}  // namespace jf

