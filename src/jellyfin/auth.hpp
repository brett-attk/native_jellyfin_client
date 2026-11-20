#pragma once

#include <string>

namespace jf::api {

struct DeviceInfo {
  std::string client = "jellyfin-cpp";
  std::string device = "Linux";
  std::string device_id;
  std::string version;
};

std::string make_device_id();
std::string authorization_header(const DeviceInfo& device,
                                 const std::string& token = {});

}  // namespace jf::api
