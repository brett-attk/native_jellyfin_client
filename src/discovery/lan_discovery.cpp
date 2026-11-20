#include "discovery/lan_discovery.hpp"

#include "infra/logging.hpp"

#include <glib.h>

#include <arpa/inet.h>
#include <fcntl.h>
#include <ifaddrs.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include <atomic>
#include <chrono>
#include <cstring>
#include <map>
#include <mutex>
#include <nlohmann/json.hpp>
#include <set>
#include <string>
#include <thread>
#include <vector>

namespace jf::discovery {
namespace {

struct CallbackBundle {
  LanDiscovery::ProgressCb progress;
  LanDiscovery::ResultCb done;
};

void post_progress(CallbackBundle* bundle, std::string status) {
  auto* payload =
      new std::pair<CallbackBundle*, std::string>(bundle, std::move(status));
  g_idle_add(
      +[](gpointer data) -> gboolean {
        auto* p = static_cast<std::pair<CallbackBundle*, std::string>*>(data);
        try {
          if (p->first && p->first->progress) {
            p->first->progress(p->second);
          }
        } catch (...) {
        }
        delete p;
        return G_SOURCE_REMOVE;
      },
      payload);
}

void post_done(CallbackBundle* bundle, std::vector<ServerInfo> servers) {
  auto* payload = new std::pair<CallbackBundle*, std::vector<ServerInfo>>(
      bundle, std::move(servers));
  g_idle_add(
      +[](gpointer data) -> gboolean {
        auto* p =
            static_cast<std::pair<CallbackBundle*, std::vector<ServerInfo>>*>(
                data);
        try {
          if (p->first && p->first->done) {
            p->first->done(std::move(p->second));
          }
        } catch (...) {
        }
        delete p->first;
        delete p;
        return G_SOURCE_REMOVE;
      },
      payload);
}

std::string normalize_url(std::string url) {
  while (!url.empty() && url.back() == '/') {
    url.pop_back();
  }
  return url;
}

std::vector<in_addr_t> broadcast_targets() {
  std::vector<in_addr_t> out;
  out.push_back(INADDR_BROADCAST);

  ifaddrs* ifaddr = nullptr;
  if (getifaddrs(&ifaddr) != 0) {
    return out;
  }
  std::set<in_addr_t> seen;
  seen.insert(INADDR_BROADCAST);
  for (ifaddrs* ifa = ifaddr; ifa; ifa = ifa->ifa_next) {
    if (!ifa->ifa_addr || ifa->ifa_addr->sa_family != AF_INET) {
      continue;
    }
    if (!ifa->ifa_broadaddr) {
      continue;
    }
    auto* b = reinterpret_cast<sockaddr_in*>(ifa->ifa_broadaddr);
    if (seen.insert(b->sin_addr.s_addr).second) {
      out.push_back(b->sin_addr.s_addr);
    }
  }
  freeifaddrs(ifaddr);
  return out;
}

void jellyfin_udp_discover(CallbackBundle* bundle, unsigned timeout_ms,
                           std::map<std::string, ServerInfo>* found,
                           std::mutex* found_mutex) {
  post_progress(bundle, "Broadcasting Jellyfin discovery…");

  int fd = ::socket(AF_INET, SOCK_DGRAM, 0);
  if (fd < 0) {
    JF_LOG_WARN("discovery", "udp_socket_failed");
    return;
  }

  int yes = 1;
  setsockopt(fd, SOL_SOCKET, SO_BROADCAST, &yes, sizeof(yes));
  setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));

  int flags = fcntl(fd, F_GETFL, 0);
  fcntl(fd, F_SETFL, flags | O_NONBLOCK);

  sockaddr_in bind_addr{};
  bind_addr.sin_family = AF_INET;
  bind_addr.sin_addr.s_addr = INADDR_ANY;
  bind_addr.sin_port = 0;
  if (bind(fd, reinterpret_cast<sockaddr*>(&bind_addr), sizeof(bind_addr)) <
      0) {
    ::close(fd);
    JF_LOG_WARN("discovery", "udp_bind_failed");
    return;
  }

  const char* payload = "Who is JellyfinServer?";
  const auto targets = broadcast_targets();
  for (in_addr_t addr : targets) {
    sockaddr_in dest{};
    dest.sin_family = AF_INET;
    dest.sin_port = htons(7359);
    dest.sin_addr.s_addr = addr;
    sendto(fd, payload, std::strlen(payload), 0,
           reinterpret_cast<sockaddr*>(&dest), sizeof(dest));
  }

  const auto deadline =
      std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
  char buf[4096];
  while (std::chrono::steady_clock::now() < deadline) {
    sockaddr_in from{};
    socklen_t from_len = sizeof(from);
    const ssize_t n =
        recvfrom(fd, buf, sizeof(buf) - 1, 0, reinterpret_cast<sockaddr*>(&from),
                 &from_len);
    if (n <= 0) {
      std::this_thread::sleep_for(std::chrono::milliseconds(40));
      continue;
    }
    buf[n] = '\0';
    try {
      auto j = nlohmann::json::parse(buf);
      std::string address =
          j.contains("Address") && j["Address"].is_string()
              ? j["Address"].get<std::string>()
              : std::string{};
      std::string name = j.contains("Name") && j["Name"].is_string()
                             ? j["Name"].get<std::string>()
                             : std::string{"Jellyfin"};
      address = normalize_url(address);
      if (address.empty()) {
        continue;
      }
      {
        std::lock_guard<std::mutex> lock(*found_mutex);
        if (found->count(address)) {
          continue;
        }
        (*found)[address] = ServerInfo{name, address};
      }
      post_progress(bundle, "Found " + name);
    } catch (...) {
    }
  }
  ::close(fd);
}

}  // namespace

void LanDiscovery::start(ProgressCb progress, ResultCb done,
                         unsigned timeout_ms) {
  auto* bundle = new CallbackBundle{std::move(progress), std::move(done)};
  std::thread([bundle, timeout_ms] {
    std::map<std::string, ServerInfo> found;
    std::mutex found_mutex;
    try {
      jellyfin_udp_discover(bundle, timeout_ms, &found, &found_mutex);
    } catch (const std::exception& exc) {
      JF_LOG_ERROR("discovery", "failed", "err", exc.what());
    }
    std::vector<ServerInfo> servers;
    {
      std::lock_guard<std::mutex> lock(found_mutex);
      for (auto& kv : found) {
        servers.push_back(std::move(kv.second));
      }
    }
    post_done(bundle, std::move(servers));
  }).detach();
}

}  // namespace jf::discovery
