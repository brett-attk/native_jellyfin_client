#include "model/settings.hpp"

#include "infra/logging.hpp"
#include "infra/paths.hpp"

#include <fstream>
#include <stdexcept>

#include <nlohmann/json.hpp>

namespace jf {
namespace {

void atomic_write(const fs::path& path, const std::string& data) {
  std::error_code ec;
  fs::create_directories(path.parent_path(), ec);
  const fs::path tmp = path.string() + ".tmp";
  {
    std::ofstream out(tmp, std::ios::trunc);
    if (!out) {
      throw std::runtime_error("Failed to write " + tmp.string());
    }
    out << data;
  }
  fs::rename(tmp, path, ec);
  if (ec) {
    throw std::runtime_error("Failed to rename settings: " + ec.message());
  }
}

}  // namespace

AppSettings load_settings() {
  AppSettings s;
  const auto path = Paths::settings_file();
  std::error_code ec;
  if (!fs::exists(path, ec)) {
    return s;
  }
  try {
    std::ifstream in(path);
    nlohmann::json j;
    in >> j;
    if (j.contains("osc_enabled") && j["osc_enabled"].is_boolean()) {
      s.osc_enabled = j["osc_enabled"].get<bool>();
    }
    if (j.contains("volume") && j["volume"].is_number_integer()) {
      s.volume = j["volume"].get<int>();
    }
    if (j.contains("max_bitrate_bps") && j["max_bitrate_bps"].is_number_integer()) {
      s.max_bitrate_bps = j["max_bitrate_bps"].get<int>();
    }
  } catch (const std::exception& exc) {
    JF_LOG_WARN("settings", "load_failed", "err", exc.what());
  }
  return s;
}

void save_settings(const AppSettings& settings) {
  nlohmann::json j = {{"osc_enabled", settings.osc_enabled},
                      {"volume", settings.volume},
                      {"max_bitrate_bps", settings.max_bitrate_bps}};
  try {
    atomic_write(Paths::settings_file(), j.dump(2));
    JF_LOG_DEBUG("settings", "saved", "volume", settings.volume,
                 "max_bitrate_bps", settings.max_bitrate_bps);
  } catch (const std::exception& exc) {
    JF_LOG_ERROR("settings", "save_failed", "err", exc.what());
  }
}

}  // namespace jf
