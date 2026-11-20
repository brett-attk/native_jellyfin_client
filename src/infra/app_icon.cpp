#include "infra/app_icon.hpp"

#include "infra/logging.hpp"

#include <cstdlib>
#include <filesystem>
#include <string>
#include <vector>

namespace jf {
namespace {

namespace fs = std::filesystem;

std::vector<fs::path> icon_candidates(int size) {
  std::vector<fs::path> paths;

#ifdef JF_CPP_ICON_DIR
  const fs::path icon_dir = JF_CPP_ICON_DIR;
  paths.push_back(icon_dir / ("jellyfin-cpp-" + std::to_string(size) + ".png"));
  paths.push_back(icon_dir / "jellyfin-cpp.png");
#endif

  const char* home = std::getenv("HOME");
  if (home) {
    paths.push_back(fs::path(home) / ".local/share/icons/hicolor" /
                    (std::to_string(size) + "x" + std::to_string(size)) /
                    "apps/jellyfin-cpp.png");
  }
  paths.push_back("/usr/local/share/icons/hicolor/" + std::to_string(size) +
                  "x" + std::to_string(size) + "/apps/jellyfin-cpp.png");
  paths.push_back("/usr/share/icons/hicolor/" + std::to_string(size) + "x" +
                  std::to_string(size) + "/apps/jellyfin-cpp.png");
  return paths;
}

}  // namespace

Glib::RefPtr<Gdk::Pixbuf> load_app_icon(int size) {
  try {
    if (Gtk::IconTheme::get_default()->has_icon("jellyfin-cpp")) {
      return Gtk::IconTheme::get_default()->load_icon(
          "jellyfin-cpp", size, Gtk::ICON_LOOKUP_USE_BUILTIN);
    }
  } catch (...) {
  }

  for (const auto& path : icon_candidates(size)) {
    std::error_code ec;
    if (!fs::exists(path, ec)) {
      continue;
    }
    try {
      return Gdk::Pixbuf::create_from_file(path.string(), size, size, true);
    } catch (const Glib::Error& exc) {
      JF_LOG_WARN("ui", "icon_load_failed", "path", path.string(), "err",
                  exc.what());
    }
  }

#ifdef JF_CPP_ICON_DIR
  try {
    const fs::path fallback = fs::path(JF_CPP_ICON_DIR) / "jellyfin-cpp.png";
    if (fs::exists(fallback)) {
      return Gdk::Pixbuf::create_from_file(fallback.string(), size, size, true);
    }
  } catch (const Glib::Error& exc) {
    JF_LOG_WARN("ui", "icon_bundled_load_failed", "err", exc.what());
  }
#endif
  return {};
}

void apply_app_icon() {
  auto icon = load_app_icon(256);
  if (!icon) {
    JF_LOG_WARN("ui", "icon_missing");
    return;
  }
  std::vector<Glib::RefPtr<Gdk::Pixbuf>> list;
  for (int size : {16, 32, 48, 64, 128, 256}) {
    auto sized = load_app_icon(size);
    if (sized) {
      list.push_back(sized);
    }
  }
  if (!list.empty()) {
    Gtk::Window::set_default_icon_list(list);
  } else {
    Gtk::Window::set_default_icon(icon);
  }
}

}  // namespace jf
