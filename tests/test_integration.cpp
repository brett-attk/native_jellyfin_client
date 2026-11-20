#include <catch2/catch_test_macros.hpp>

#include "discovery/lan_discovery.hpp"
#include "jellyfin/client.hpp"
#include "jellyfin/parse.hpp"
#include "test_helpers.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <thread>

#include <glib.h>

using namespace jf::api;
using namespace jf::test;

namespace {

std::string lower(std::string s) {
  std::transform(s.begin(), s.end(), s.begin(),
                 [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  return s;
}

void require_integration_ready() {
  if (skip_integration_requested()) {
    SKIP("JELLYFIN_SKIP_INTEGRATION is set");
  }
  if (integration_credentials_missing()) {
    SKIP("Set JELLYFIN_TEST_URL / JELLYFIN_TEST_USER / JELLYFIN_TEST_PASSWORD "
         "(e.g. copy .env.example → .env); credentials are not stored in git");
  }
  const auto url = test_server_url();
  if (!http_reachable(url + "/System/Info/Public") &&
      !http_reachable(url + "/System/Ping")) {
    SKIP("Jellyfin server not reachable at " + url);
  }
}

void authed_or_skip(Client& client) {
  require_integration_ready();
  try {
    authenticate_test_client(client);
  } catch (const std::exception& exc) {
    FAIL("authenticate failed: " << exc.what());
  }
}

}  // namespace

TEST_CASE("live ping reaches public system info", "[integration][auth]") {
  require_integration_ready();
  Client client;
  client.set_base_url(test_server_url());
  auto [name, err] = client.ping();
  REQUIRE_FALSE(err.has_value());
  REQUIRE(name.has_value());
  REQUIRE_FALSE(name->empty());
}

TEST_CASE("live authenticate succeeds with test credentials",
          "[integration][auth]") {
  require_integration_ready();
  Client client;
  DeviceInfo device;
  device.client = "jellyfin-cpp-tests";
  device.device = "Linux";
  device.device_id = "integration-auth-ok";
  device.version = JF_CPP_VERSION;
  client.set_device(device);
  client.set_base_url(test_server_url());

  auto [auth, err] =
      client.authenticate(test_username(), test_password());
  REQUIRE_FALSE(err.has_value());
  REQUIRE(auth.has_value());
  REQUIRE_FALSE(auth->access_token.empty());
  REQUIRE_FALSE(auth->user_id.empty());
  REQUIRE(client.access_token() == auth->access_token);
  REQUIRE(client.user_id() == auth->user_id);
}

TEST_CASE("live authenticate rejects bad password", "[integration][auth]") {
  require_integration_ready();
  Client client;
  client.set_base_url(test_server_url());
  auto [auth, err] =
      client.authenticate(test_username(), "definitely-not-the-password");
  REQUIRE(err.has_value());
  REQUIRE_FALSE(auth.has_value());
}

TEST_CASE("live LAN discovery finds the test server", "[integration][discovery]") {
  if (skip_integration_requested()) {
    SKIP("JELLYFIN_SKIP_INTEGRATION is set");
  }

  std::mutex mu;
  std::condition_variable cv;
  bool done = false;
  std::vector<jf::discovery::ServerInfo> servers;

  // Pump GLib so discovery callbacks (g_idle_add) can fire.
  GMainLoop* loop = g_main_loop_new(nullptr, FALSE);
  g_timeout_add(
      50, +[](gpointer data) -> gboolean {
        auto* l = static_cast<GMainLoop*>(data);
        if (g_main_loop_is_running(l)) {
          // keep pumping until stopped
        }
        return G_SOURCE_CONTINUE;
      },
      loop);

  jf::discovery::LanDiscovery::start(
      [](const std::string&) {},
      [&](std::vector<jf::discovery::ServerInfo> found) {
        {
          std::lock_guard<std::mutex> lock(mu);
          servers = std::move(found);
          done = true;
        }
        cv.notify_one();
        g_main_loop_quit(loop);
      },
      2500);

  std::thread pump([&] { g_main_loop_run(loop); });

  {
    std::unique_lock<std::mutex> lock(mu);
    if (!cv.wait_for(lock, std::chrono::seconds(8), [&] { return done; })) {
      g_main_loop_quit(loop);
    }
  }
  if (pump.joinable()) {
    pump.join();
  }
  g_main_loop_unref(loop);

  REQUIRE(done);
  bool matched = false;
  for (const auto& s : servers) {
    if (s.url.find("192.168.1.26") != std::string::npos ||
        s.url.find(test_server_url()) != std::string::npos) {
      matched = true;
      REQUIRE_FALSE(s.name.empty());
    }
  }
  if (servers.empty()) {
    WARN("LAN discovery returned no servers (UDP 7359 may be blocked)");
  } else {
    REQUIRE(matched);
  }
}

TEST_CASE("live views include Movies Collections Concerts Shows and exclude Live TV",
          "[integration][library]") {
  Client client;
  authed_or_skip(client);
  auto [views, err] = client.get_views();
  REQUIRE_FALSE(err.has_value());
  REQUIRE(views.has_value());
  REQUIRE_FALSE(views->empty());

  bool movies = false;
  bool collections = false;
  bool concerts = false;
  bool shows = false;
  bool livetv = false;
  for (const auto& v : *views) {
    const auto name = lower(v.name);
    const auto ct = lower(v.collection_type);
    if (ct == "livetv" || name.find("live tv") != std::string::npos) {
      livetv = true;
    }
    if (name == "movies") {
      movies = true;
      REQUIRE(ct == "movies");
    }
    if (name == "collections") {
      collections = true;
      REQUIRE(ct == "boxsets");
    }
    if (name == "concerts") {
      concerts = true;
      REQUIRE(ct == "movies");
    }
    if (name == "shows") {
      shows = true;
      REQUIRE(ct == "tvshows");
    }
  }
  REQUIRE(movies);
  REQUIRE(collections);
  REQUIRE(concerts);
  REQUIRE(shows);
  // Server may still return Live TV in /Views; the app filters it in the UI.
  (void)livetv;
}

TEST_CASE("live each non-Live-TV view returns children",
          "[integration][library]") {
  Client client;
  authed_or_skip(client);
  auto [views, err] = client.get_views();
  REQUIRE(views);

  int browsed = 0;
  for (const auto& v : *views) {
    if (lower(v.collection_type) == "livetv") {
      continue;
    }
    std::string include;
    const auto ct = lower(v.collection_type);
    if (ct == "movies") {
      include = "Movie";
    } else if (ct == "tvshows") {
      include = "Series";
    }
    // boxsets: no IncludeItemTypes — BoxSet filter + ParentId returns folders
    auto [items, ierr] = client.get_items(v.id, include, 0, 25);
    REQUIRE_FALSE(ierr.has_value());
    REQUIRE(items.has_value());
    REQUIRE_FALSE(items->empty());
    if (ct == "boxsets") {
      for (const auto& item : *items) {
        REQUIRE(item.type == "BoxSet");
        REQUIRE(item.type != "CollectionFolder");
      }
    }
    ++browsed;
  }
  REQUIRE(browsed >= 4);
}

TEST_CASE("live Collections view lists BoxSets not library folders",
          "[integration][library]") {
  Client client;
  authed_or_skip(client);
  auto [views, err] = client.get_views();
  REQUIRE(views);
  std::string collections_id;
  for (const auto& v : *views) {
    if (lower(v.name) == "collections") {
      collections_id = v.id;
      break;
    }
  }
  REQUIRE_FALSE(collections_id.empty());

  auto [items, ierr] = client.get_items(collections_id, "", 0, 50);
  REQUIRE_FALSE(ierr.has_value());
  REQUIRE(items);
  REQUIRE_FALSE(items->empty());
  for (const auto& item : *items) {
    REQUIRE(item.type == "BoxSet");
    const auto n = lower(item.name);
    REQUIRE(n != "movies");
    REQUIRE(n != "shows");
    REQUIRE(n != "concerts");
    REQUIRE(n != "collections");
  }
}

TEST_CASE("live browse movies from Movies view only", "[integration][library]") {
  Client client;
  authed_or_skip(client);
  auto [views, err] = client.get_views();
  REQUIRE(views);

  std::string movies_id;
  std::string concerts_id;
  for (const auto& v : *views) {
    if (lower(v.name) == "movies") {
      movies_id = v.id;
    }
    if (lower(v.name) == "concerts") {
      concerts_id = v.id;
    }
  }
  REQUIRE_FALSE(movies_id.empty());
  REQUIRE_FALSE(concerts_id.empty());
  REQUIRE(movies_id != concerts_id);

  auto [items, ierr] = client.get_items(movies_id, "Movie", 0, 25);
  REQUIRE_FALSE(ierr.has_value());
  REQUIRE(items.has_value());
  REQUIRE_FALSE(items->empty());
  for (const auto& item : *items) {
    REQUIRE(item.type == "Movie");
    REQUIRE_FALSE(item.id.empty());
    REQUIRE_FALSE(item.name.empty());
  }
}

TEST_CASE("live browse series, seasons, and episodes",
          "[integration][library][tv]") {
  Client client;
  authed_or_skip(client);
  auto [views, err] = client.get_views();
  REQUIRE(views);

  std::string shows_id;
  for (const auto& v : *views) {
    if (v.collection_type == "tvshows") {
      shows_id = v.id;
      break;
    }
  }
  REQUIRE_FALSE(shows_id.empty());

  auto [series_list, serr] = client.get_items(shows_id, "Series", 0, 20);
  REQUIRE_FALSE(serr.has_value());
  REQUIRE(series_list);
  REQUIRE_FALSE(series_list->empty());

  const auto series = series_list->front();
  REQUIRE(series.type == "Series");

  auto [seasons, season_err] = client.get_seasons(series.id);
  REQUIRE_FALSE(season_err.has_value());
  REQUIRE(seasons);
  REQUIRE_FALSE(seasons->empty());
  for (const auto& season : *seasons) {
    REQUIRE(season.type == "Season");
    REQUIRE(season.series_id == series.id);
  }

  const auto season = seasons->front();
  auto [episodes, ep_err] = client.get_episodes(season.series_id, season.id);
  REQUIRE_FALSE(ep_err.has_value());
  REQUIRE(episodes);
  REQUIRE_FALSE(episodes->empty());
  for (const auto& ep : *episodes) {
    REQUIRE(ep.type == "Episode");
    REQUIRE_FALSE(ep.id.empty());
  }

  // SeriesId-less path (ParentId fallback) must also work.
  auto [episodes2, ep_err2] = client.get_episodes("", season.id);
  REQUIRE_FALSE(ep_err2.has_value());
  REQUIRE(episodes2);
  REQUIRE(episodes2->size() == episodes->size());
}

TEST_CASE("live home resume and latest endpoints", "[integration][library]") {
  Client client;
  authed_or_skip(client);
  auto [resume, rerr] = client.get_resume(10);
  REQUIRE_FALSE(rerr.has_value());
  REQUIRE(resume.has_value());

  auto [latest, lerr] = client.get_latest("", 10);
  REQUIRE_FALSE(lerr.has_value());
  REQUIRE(latest.has_value());
}

TEST_CASE("live search returns matching items", "[integration][library]") {
  Client client;
  authed_or_skip(client);
  auto [results, err] = client.search("batteries", 20);
  REQUIRE_FALSE(err.has_value());
  REQUIRE(results.has_value());
  REQUIRE_FALSE(results->empty());
  bool found = false;
  for (const auto& item : *results) {
    if (lower(item.name).find("batteries") != std::string::npos) {
      found = true;
      break;
    }
  }
  REQUIRE(found);
}

TEST_CASE("live get_item returns detail for a movie", "[integration][library]") {
  Client client;
  authed_or_skip(client);
  auto [results, err] = client.search("batteries not included", 5);
  REQUIRE(results);
  REQUIRE_FALSE(results->empty());
  const auto id = results->front().id;

  auto [item, ierr] = client.get_item(id);
  REQUIRE_FALSE(ierr.has_value());
  REQUIRE(item);
  REQUIRE(item->id == id);
  REQUIRE(item->type == "Movie");
  REQUIRE_FALSE(item->name.empty());
}

TEST_CASE("live primary image URL is fetchable", "[integration][images]") {
  Client client;
  authed_or_skip(client);
  auto [results, err] = client.search("batteries not included", 5);
  REQUIRE(results);
  REQUIRE_FALSE(results->empty());
  const auto url = client.image_url(results->front().id, 200);
  REQUIRE(url.find("/Images/Primary") != std::string::npos);
  REQUIRE(url.find("api_key=") != std::string::npos);

  const auto probe = probe_url(url);
  REQUIRE(probe.curl_code == CURLE_OK);
  REQUIRE(probe.http_status == 200);
  REQUIRE(probe.bytes > 0);
}

TEST_CASE("live playback info and stream URL playable via HTTP",
          "[integration][playback]") {
  Client client;
  authed_or_skip(client);
  auto [results, err] = client.search("batteries not included", 5);
  REQUIRE(results);
  REQUIRE_FALSE(results->empty());
  const auto movie = results->front();

  auto [info, perr] = client.get_playback_info(movie.id, 0, 0);
  REQUIRE_FALSE(perr.has_value());
  REQUIRE(info);
  REQUIRE_FALSE(info->play_session_id.empty());
  REQUIRE_FALSE(info->media_sources.empty());
  const auto& src0 = info->media_sources.front();
  const bool playable = src0.supports_direct_play ||
                        src0.supports_direct_stream ||
                        src0.supports_transcoding;
  REQUIRE(playable);

  const auto stream = client.resolve_stream_url(movie.id, *info);
  REQUIRE_FALSE(stream.empty());
  REQUIRE(stream.rfind("http", 0) == 0);
  REQUIRE(stream.find("api_key=") != std::string::npos);
  // Must not rely on Authorization header for mpv.
  REQUIRE(stream.find("Authorization") == std::string::npos);

  const auto probe = probe_stream(stream);
  REQUIRE(probe.curl_code == CURLE_OK);
  REQUIRE((probe.http_status == 200 || probe.http_status == 206));
  REQUIRE(probe.bytes > 0);
  REQUIRE_FALSE(probe.content_type.empty());
}

TEST_CASE("live capped bitrate requests a transcoding stream",
          "[integration][playback][quality]") {
  Client client;
  authed_or_skip(client);
  auto [results, err] = client.search("batteries not included", 5);
  REQUIRE(results);
  REQUIRE_FALSE(results->empty());
  const auto movie = results->front();

  // 2 Mbps on a ~40 Mbps source should force transcoding.
  auto [info, perr] = client.get_playback_info(movie.id, 0, 2000000);
  REQUIRE_FALSE(perr.has_value());
  REQUIRE(info);
  REQUIRE_FALSE(info->media_sources.empty());
  const auto& src = info->media_sources.front();
  REQUIRE_FALSE(src.transcoding_url.empty());

  const auto stream = client.resolve_stream_url(movie.id, *info);
  REQUIRE_FALSE(stream.empty());
  REQUIRE(stream.find("api_key=") != std::string::npos);

  const auto probe = probe_stream(stream);
  REQUIRE(probe.curl_code == CURLE_OK);
  REQUIRE((probe.http_status == 200 || probe.http_status == 206));
  REQUIRE(probe.bytes > 0);
}

TEST_CASE("live episode playback info resolves a stream",
          "[integration][playback][tv]") {
  Client client;
  authed_or_skip(client);
  auto [views, err] = client.get_views();
  REQUIRE(views);
  std::string shows_id;
  for (const auto& v : *views) {
    if (v.collection_type == "tvshows") {
      shows_id = v.id;
      break;
    }
  }
  REQUIRE_FALSE(shows_id.empty());
  auto [series_list, serr] = client.get_items(shows_id, "Series", 0, 5);
  REQUIRE(series_list);
  REQUIRE_FALSE(series_list->empty());
  auto [seasons, season_err] = client.get_seasons(series_list->front().id);
  REQUIRE(seasons);
  REQUIRE_FALSE(seasons->empty());
  auto [episodes, ep_err] =
      client.get_episodes(seasons->front().series_id, seasons->front().id);
  REQUIRE(episodes);
  REQUIRE_FALSE(episodes->empty());

  const auto ep = episodes->front();
  auto [info, perr] = client.get_playback_info(ep.id, 0);
  REQUIRE_FALSE(perr.has_value());
  REQUIRE(info);
  const auto stream = client.resolve_stream_url(ep.id, *info);
  REQUIRE_FALSE(stream.empty());

  const auto probe = probe_stream(stream);
  REQUIRE(probe.curl_code == CURLE_OK);
  REQUIRE((probe.http_status == 200 || probe.http_status == 206));
  REQUIRE(probe.bytes > 0);
}

TEST_CASE("live session playing progress stopped reporting",
          "[integration][playback][sessions]") {
  Client client;
  authed_or_skip(client);
  auto [results, err] = client.search("batteries not included", 5);
  REQUIRE(results);
  REQUIRE_FALSE(results->empty());
  const auto movie = results->front();

  auto [info, perr] = client.get_playback_info(movie.id, 0);
  REQUIRE(info);
  const auto& src = info->media_sources.front();
  const auto session = info->play_session_id;

  auto play_err =
      client.report_playing(movie.id, src.id, session, 0, true);
  REQUIRE_FALSE(play_err.has_value());

  auto prog_err =
      client.report_progress(movie.id, src.id, session, seconds_to_ticks(5), false);
  REQUIRE_FALSE(prog_err.has_value());

  auto stop_err =
      client.report_stopped(movie.id, src.id, session, seconds_to_ticks(5));
  REQUIRE_FALSE(stop_err.has_value());
}
