#pragma once

#include "jellyfin/auth.hpp"

#include <optional>
#include <string>

namespace jf {

struct SessionData {
  std::string server_url;
  std::string username;
  std::string access_token;
  std::string user_id;
  api::DeviceInfo device;
};

std::optional<SessionData> load_session();
void save_session(const SessionData& session);
void clear_session();

}  // namespace jf
