#pragma once

#include <functional>
#include <string>
#include <vector>

namespace jf::discovery {

struct ServerInfo {
  std::string name;
  std::string url;
};

class LanDiscovery {
 public:
  using ProgressCb = std::function<void(const std::string& status)>;
  using ResultCb = std::function<void(std::vector<ServerInfo>)>;

  // Background thread; callbacks marshaled to GLib main loop via g_idle_add.
  static void start(ProgressCb progress, ResultCb done,
                    unsigned timeout_ms = 2500);
};

}  // namespace jf::discovery
