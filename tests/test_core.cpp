#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "infra/paths.hpp"
#include "jellyfin/auth.hpp"
#include "jellyfin/client.hpp"
#include "jellyfin/parse.hpp"
#include "model/playback_quality.hpp"
#include "model/session_store.hpp"
#include "model/settings.hpp"

#include <cstdlib>
#include <filesystem>
#include <unistd.h>

#include <nlohmann/json.hpp>

using namespace jf::api;
namespace fs = std::filesystem;

TEST_CASE("authorization_header includes token when provided", "[unit][auth]") {
  DeviceInfo d;
  d.client = "jellyfin-cpp";
  d.device = "Linux";
  d.device_id = "abc123";
  d.version = "0.1.0";
  const auto h = authorization_header(d, "tok");
  REQUIRE(h.find("MediaBrowser") != std::string::npos);
  REQUIRE(h.find("DeviceId=\"abc123\"") != std::string::npos);
  REQUIRE(h.find("Token=\"tok\"") != std::string::npos);
}

TEST_CASE("authorization_header omits token when empty", "[unit][auth]") {
  DeviceInfo d;
  d.device_id = "dev";
  d.version = "0.1.0";
  const auto h = authorization_header(d, "");
  REQUIRE(h.find("Token=") == std::string::npos);
  REQUIRE(h.find("MediaBrowser") != std::string::npos);
}

TEST_CASE("make_device_id returns non-empty hex", "[unit][auth]") {
  const auto a = make_device_id();
  const auto b = make_device_id();
  REQUIRE(a.size() >= 16);
  REQUIRE(b.size() >= 16);
  REQUIRE(a != b);
}

TEST_CASE("parse_item reads core fields", "[unit][parse]") {
  nlohmann::json j = {
      {"Id", "id-1"},
      {"Name", "Test Movie"},
      {"Type", "Movie"},
      {"CollectionType", "movies"},
      {"Overview", "Hello"},
      {"ProductionYear", 2020},
      {"RunTimeTicks", 36000000000LL},
      {"ImageTags", {{"Primary", "tag"}}},
      {"UserData",
       {{"PlaybackPositionTicks", 10000000}, {"Played", false}}},
  };
  const auto item = parse_item(j);
  REQUIRE(item.id == "id-1");
  REQUIRE(item.name == "Test Movie");
  REQUIRE(item.type == "Movie");
  REQUIRE(item.collection_type == "movies");
  REQUIRE(item.has_primary_image);
  REQUIRE(item.user_data.playback_position_ticks == 10000000);
}

TEST_CASE("parse_items accepts bare array and Items wrapper", "[unit][parse]") {
  nlohmann::json arr = nlohmann::json::array(
      {{{"Id", "a"}, {"Name", "A"}, {"Type", "Movie"}}});
  REQUIRE(parse_items(arr).size() == 1);
  nlohmann::json wrapped = {{"Items", arr}, {"TotalRecordCount", 1}};
  REQUIRE(parse_items(wrapped).size() == 1);
}

TEST_CASE("parse_auth_result extracts token and user", "[unit][parse]") {
  nlohmann::json j = {{"AccessToken", "tok123"},
                      {"User", {{"Id", "uid"}, {"Name", "phone"}}}};
  const auto r = parse_auth_result(j);
  REQUIRE(r.access_token == "tok123");
  REQUIRE(r.user_id == "uid");
  REQUIRE(r.user_name == "phone");
}

TEST_CASE("parse_item tolerates bad and partial JSON", "[unit][parse]") {
  REQUIRE(parse_item(nlohmann::json()).id.empty());
  REQUIRE(parse_item(nlohmann::json::array()).id.empty());
  nlohmann::json junk = {
      {"Id", 42},
      {"Name", true},
      {"ProductionYear", "not-a-year"},
      {"RunTimeTicks", nullptr},
      {"UserData", "nope"},
  };
  const auto item = parse_item(junk);
  // Coerced / ignored fields must not throw; id may be stringified number.
  REQUIRE_FALSE(item.name.empty());
  REQUIRE(item.name != "null");
}

TEST_CASE("paths ensure_dir creates cache tree", "[unit][paths]") {
  auto dir = jf::Paths::image_cache_dir() / "unit-test-tmp";
  REQUIRE(jf::Paths::ensure_dir(dir));
  REQUIRE(fs::is_directory(dir));
  std::error_code ec;
  fs::remove_all(dir, ec);
}

TEST_CASE("ticks conversion helpers", "[unit][parse]") {
  REQUIRE(seconds_to_ticks(1.0) == 10'000'000);
  REQUIRE(ticks_to_seconds(10'000'000) == Catch::Approx(1.0));
  REQUIRE(ticks_to_hms(36000000000LL) == "1:00:00");
  REQUIRE(ticks_to_hms(900000000LL) == "1:30");
}

TEST_CASE("parse_playback_info reads media sources", "[unit][parse]") {
  nlohmann::json j = {
      {"PlaySessionId", "sess"},
      {"MediaSources",
       nlohmann::json::array(
           {{{"Id", "ms1"},
             {"SupportsDirectPlay", true},
             {"DirectStreamUrl", "/Videos/x/stream"},
             {"TranscodingUrl", ""},
             {"MediaStreams",
              nlohmann::json::array(
                  {{{"Index", 2},
                    {"Type", "Subtitle"},
                    {"Codec", "subrip"},
                    {"Language", "eng"},
                    {"DisplayTitle", "English"},
                    {"DeliveryMethod", "External"},
                    {"IsExternal", true},
                    {"IsTextSubtitleStream", true}}})}}})},
  };
  const auto info = parse_playback_info(j);
  REQUIRE(info.play_session_id == "sess");
  REQUIRE(info.media_sources.size() == 1);
  REQUIRE(info.media_sources[0].direct_stream_url == "/Videos/x/stream");
  REQUIRE(info.media_sources[0].media_streams.size() == 1);
  REQUIRE(info.media_sources[0].media_streams[0].type == "Subtitle");
  REQUIRE(info.media_sources[0].media_streams[0].index == 2);
  REQUIRE(info.media_sources[0].media_streams[0].display_title == "English");
}

TEST_CASE("subtitle_stream_url builds vtt endpoint with api_key",
          "[unit][client]") {
  Client client;
  client.set_base_url("http://example.test:8096");
  client.set_token("secret", "user");
  MediaStream stream;
  stream.index = 3;
  stream.codec = "subrip";
  stream.type = "Subtitle";
  const auto url = client.subtitle_stream_url("item1", "ms1", stream);
  REQUIRE(url.find("/Videos/item1/ms1/Subtitles/3/Stream.srt") !=
          std::string::npos);
  REQUIRE(url.find("api_key=secret") != std::string::npos);
}

TEST_CASE("parse_playback_info handles direct-play without stream URLs",
          "[unit][parse]") {
  nlohmann::json j = {
      {"PlaySessionId", "sess"},
      {"MediaSources",
       nlohmann::json::array(
           {{{"Id", "item1"},
             {"SupportsDirectPlay", true},
             {"SupportsDirectStream", true},
             {"SupportsTranscoding", true}}})},
  };
  const auto info = parse_playback_info(j);
  REQUIRE(info.media_sources.size() == 1);
  REQUIRE(info.media_sources[0].supports_direct_play);
  REQUIRE(info.media_sources[0].direct_stream_url.empty());
  REQUIRE(info.media_sources[0].transcoding_url.empty());
}

TEST_CASE("resolve_stream_url builds static stream with api_key",
          "[unit][client]") {
  Client client;
  client.set_base_url("http://example.test:8096");
  client.set_token("secret-token", "user");
  PlaybackInfo info;
  info.play_session_id = "sess";
  MediaSource src;
  src.id = "item1";
  src.supports_direct_play = true;
  src.supports_direct_stream = true;
  info.media_sources.push_back(src);

  const auto url = client.resolve_stream_url("item1", info);
  REQUIRE(url.find("http://example.test:8096/Videos/item1/stream") == 0);
  REQUIRE(url.find("static=true") != std::string::npos);
  REQUIRE(url.find("mediaSourceId=item1") != std::string::npos);
  REQUIRE(url.find("api_key=secret-token") != std::string::npos);
}

TEST_CASE("resolve_stream_url prefers DirectStreamUrl and appends api_key",
          "[unit][client]") {
  Client client;
  client.set_base_url("http://example.test:8096");
  client.set_token("tok", "user");
  PlaybackInfo info;
  MediaSource src;
  src.id = "ms";
  src.direct_stream_url = "/Videos/x/stream.mkv?static=true";
  src.transcoding_url = "/videos/x/master.m3u8";
  src.supports_direct_stream = true;
  info.media_sources.push_back(src);

  const auto url = client.resolve_stream_url("x", info);
  REQUIRE(url.find("/Videos/x/stream.mkv") != std::string::npos);
  REQUIRE(url.find("master.m3u8") == std::string::npos);
  REQUIRE(url.find("api_key=tok") != std::string::npos);
}

TEST_CASE("set_base_url adds http scheme when missing", "[unit][client]") {
  Client client;
  client.set_base_url("192.168.1.26:8096");
  REQUIRE(client.base_url() == "http://192.168.1.26:8096");
}

TEST_CASE("OSC is off by default", "[unit][settings]") {
  const auto tmp = fs::temp_directory_path() /
                   ("jf-settings-default-" + std::to_string(getpid()));
  fs::create_directories(tmp);
  setenv("XDG_CONFIG_HOME", tmp.c_str(), 1);

  REQUIRE_FALSE(jf::AppSettings{}.osc_enabled);
  REQUIRE_FALSE(jf::load_settings().osc_enabled);  // no settings.json yet

  fs::remove_all(tmp);
  unsetenv("XDG_CONFIG_HOME");
}

TEST_CASE("settings persist under XDG_CONFIG_HOME", "[unit][settings]") {
  const auto tmp = fs::temp_directory_path() /
                   ("jf-settings-test-" + std::to_string(getpid()));
  fs::create_directories(tmp);
  setenv("XDG_CONFIG_HOME", tmp.c_str(), 1);

  jf::AppSettings s;
  s.osc_enabled = false;
  s.volume = 42;
  s.max_bitrate_bps = 4000000;
  jf::save_settings(s);
  const auto loaded = jf::load_settings();
  REQUIRE_FALSE(loaded.osc_enabled);
  REQUIRE(loaded.volume == 42);
  REQUIRE(loaded.max_bitrate_bps == 4000000);

  fs::remove_all(tmp);
  unsetenv("XDG_CONFIG_HOME");
}

TEST_CASE("quality presets and labels", "[unit][quality]") {
  REQUIRE(jf::quality_label(0) == "Auto (Direct Play)");
  REQUIRE(jf::quality_label(2000000) == "2 Mbps");
  REQUIRE(jf::effective_max_streaming_bitrate(0) == 120000000);
  REQUIRE(jf::effective_max_streaming_bitrate(4000000) == 4000000);
  REQUIRE_FALSE(jf::quality_presets().empty());
}

TEST_CASE("session store round-trip and clear", "[unit][session]") {
  const auto tmp = fs::temp_directory_path() /
                   ("jf-session-test-" + std::to_string(getpid()));
  fs::create_directories(tmp);
  setenv("XDG_CONFIG_HOME", tmp.c_str(), 1);

  jf::SessionData session;
  session.server_url = "http://192.168.1.26:8096";
  session.username = "phone";
  session.access_token = "tok";
  session.user_id = "uid";
  session.device.device_id = "dev123";
  jf::save_session(session);

  auto loaded = jf::load_session();
  REQUIRE(loaded.has_value());
  REQUIRE(loaded->server_url == session.server_url);
  REQUIRE(loaded->username == "phone");
  REQUIRE(loaded->access_token == "tok");
  REQUIRE(loaded->user_id == "uid");

  jf::clear_session();
  REQUIRE_FALSE(jf::load_session().has_value());

  fs::remove_all(tmp);
  unsetenv("XDG_CONFIG_HOME");
}
