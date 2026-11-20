#include "jellyfin/auth.hpp"

#include <fstream>
#include <random>
#include <sstream>

#ifndef JF_CPP_VERSION
#define JF_CPP_VERSION "0.1.0"
#endif

namespace jf::api {
namespace {

std::string random_hex(size_t bytes) {
  static thread_local std::mt19937 rng{std::random_device{}()};
  std::uniform_int_distribution<int> dist(0, 255);
  std::ostringstream oss;
  oss << std::hex;
  for (size_t i = 0; i < bytes; ++i) {
    const int v = dist(rng);
    if (v < 16) {
      oss << '0';
    }
    oss << v;
  }
  return oss.str();
}

}  // namespace

std::string make_device_id() { return random_hex(16); }

std::string authorization_header(const DeviceInfo& device,
                                 const std::string& token) {
  DeviceInfo d = device;
  if (d.version.empty()) {
    d.version = JF_CPP_VERSION;
  }
  if (d.device_id.empty()) {
    d.device_id = make_device_id();
  }
  std::ostringstream oss;
  oss << "MediaBrowser Client=\"" << d.client << "\", "
      << "Device=\"" << d.device << "\", "
      << "DeviceId=\"" << d.device_id << "\", "
      << "Version=\"" << d.version << "\"";
  if (!token.empty()) {
    oss << ", Token=\"" << token << "\"";
  }
  return oss.str();
}

}  // namespace jf::api
