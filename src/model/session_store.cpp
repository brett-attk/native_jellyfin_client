#include "model/session_store.hpp"

#include "infra/logging.hpp"
#include "infra/paths.hpp"
#include "jellyfin/auth.hpp"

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
    throw std::runtime_error("Failed to rename session: " + ec.message());
  }
}

}  // namespace

std::optional<SessionData> load_session() {
  const auto path = Paths::session_file();
  std::error_code ec;
  if (!fs::exists(path, ec)) {
    return std::nullopt;
  }
  try {
    std::ifstream in(path);
    nlohmann::json j;
    in >> j;
    SessionData s;
    s.server_url = j.value("server_url", "");
    s.username = j.value("username", "");
    s.access_token = j.value("access_token", "");
    s.user_id = j.value("user_id", "");
    s.device.client = j.value("client", "jellyfin-cpp");
    s.device.device = j.value("device", "Linux");
    s.device.device_id = j.value("device_id", "");
    s.device.version = j.value("version", JF_CPP_VERSION);
    if (s.device.device_id.empty()) {
      s.device.device_id = api::make_device_id();
    }
    if (s.server_url.empty() || s.access_token.empty() || s.user_id.empty()) {
      return std::nullopt;
    }
    return s;
  } catch (const std::exception& exc) {
    JF_LOG_WARN("auth", "session_load_failed", "err", exc.what());
    return std::nullopt;
  }
}

void save_session(const SessionData& session) {
  nlohmann::json j = {
      {"server_url", session.server_url},
      {"username", session.username},
      {"access_token", session.access_token},
      {"user_id", session.user_id},
      {"client", session.device.client},
      {"device", session.device.device},
      {"device_id", session.device.device_id},
      {"version", session.device.version},
  };
  try {
    atomic_write(Paths::session_file(), j.dump(2));
    JF_LOG_INFO("auth", "session_saved", "user", session.username, "server",
                session.server_url);
  } catch (const std::exception& exc) {
    JF_LOG_ERROR("auth", "session_save_failed", "err", exc.what());
  }
}

void clear_session() {
  std::error_code ec;
  fs::remove(Paths::session_file(), ec);
}

}  // namespace jf
