/**
 * @file auth.hpp
 * @brief Device identity and Jellyfin MediaBrowser authorization header.
 */
#pragma once

#include <string>

namespace jf::api {

/** Client/device fields sent on every authenticated request. */
struct DeviceInfo {
  std::string client = "jellyfin-cpp";
  std::string device = "Linux";
  std::string device_id;
  std::string version;
};

/** Stable random device id (persisted in the session file). */
std::string make_device_id();

/**
 * Build the `Authorization: MediaBrowser …` header value.
 * @p token may be empty before login (authorize with device only).
 */
std::string authorization_header(const DeviceInfo& device,
                                 const std::string& token = {});

}  // namespace jf::api
