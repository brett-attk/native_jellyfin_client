/**
 * @file lan_discovery.hpp
 * @brief UDP Jellyfin server discovery on LAN (port 7359).
 *
 * Discovery runs on a background thread; ProgressCb / ResultCb are delivered
 * on the GLib main loop via g_idle_add so GTK can update safely.
 */
#pragma once

#include <functional>
#include <string>
#include <vector>

namespace jf::discovery {

/** One server advertised on the LAN. */
struct ServerInfo {
  std::string name;
  std::string url;
};

class LanDiscovery {
 public:
  using ProgressCb = std::function<void(const std::string& status)>;
  using ResultCb = std::function<void(std::vector<ServerInfo>)>;

  /**
   * Broadcast a WhoIsJellyServer probe and collect replies until timeout.
   * @param timeout_ms  How long to listen before invoking @p done.
   */
  static void start(ProgressCb progress, ResultCb done,
                    unsigned timeout_ms = 2500);
};

}  // namespace jf::discovery
