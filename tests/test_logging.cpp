#include "infra/logging.hpp"

#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

namespace fs = std::filesystem;

namespace {

std::string read_file(const fs::path& path) {
  std::ifstream in(path);
  std::ostringstream oss;
  oss << in.rdbuf();
  return oss.str();
}

fs::path temp_log_path() {
  const auto dir = fs::temp_directory_path() / "jellyfin-cpp-log-tests";
  fs::create_directories(dir);
  return dir / ("test-" + std::to_string(
                              std::chrono::steady_clock::now()
                                  .time_since_epoch()
                                  .count()) +
                ".log");
}

}  // namespace

TEST_CASE("structured log line has component event fields and location",
          "[unit][logging]") {
  jf::reset_logging_for_test();
  const auto path = temp_log_path();
  jf::setup_logging(path);
  jf::set_log_level(jf::LogLevel::Info);

  JF_LOG_INFO("player", "resume_seek", "pos_s", 12.5, "item_id", "abc");

  const std::string body = read_file(path);
  REQUIRE(body.find(" INFO player resume_seek") != std::string::npos);
  REQUIRE(body.find("pos_s=") != std::string::npos);
  REQUIRE(body.find("item_id=abc") != std::string::npos);
  REQUIRE(body.find("@test_logging.cpp:") != std::string::npos);
}

TEST_CASE("debug lines are suppressed at default info level",
          "[unit][logging]") {
  jf::reset_logging_for_test();
  const auto path = temp_log_path();
  jf::setup_logging(path);
  jf::set_log_level(jf::LogLevel::Info);

  JF_LOG_DEBUG("library", "viewport_sync", "cols", 4);
  JF_LOG_INFO("library", "set_items", "count", 10);

  const std::string body = read_file(path);
  REQUIRE(body.find("viewport_sync") == std::string::npos);
  REQUIRE(body.find(" INFO library set_items") != std::string::npos);
  REQUIRE(body.find("count=10") != std::string::npos);
}

TEST_CASE("debug lines appear when level is debug", "[unit][logging]") {
  jf::reset_logging_for_test();
  const auto path = temp_log_path();
  jf::setup_logging(path);
  jf::set_log_level(jf::LogLevel::Debug);

  JF_LOG_DEBUG("library", "viewport_sync", "cols", 6);

  const std::string body = read_file(path);
  REQUIRE(body.find(" DEBUG library viewport_sync") != std::string::npos);
  REQUIRE(body.find("cols=6") != std::string::npos);
}

TEST_CASE("quoted field values preserve spaces", "[unit][logging]") {
  jf::reset_logging_for_test();
  const auto path = temp_log_path();
  jf::setup_logging(path);
  jf::set_log_level(jf::LogLevel::Info);

  JF_LOG_WARN("http", "request_failed", "err", "connection reset by peer");

  const std::string body = read_file(path);
  REQUIRE(body.find(" WARNING http request_failed") != std::string::npos);
  REQUIRE(body.find("err=\"connection reset by peer\"") != std::string::npos);
}

// ---------------------------------------------------------------------------
// Credential redaction: no secret may reach the file, whatever the call site.
// ---------------------------------------------------------------------------

TEST_CASE("redact scrubs credentials embedded in text", "[unit][logging]") {
  using jf::redact;
  CHECK(redact("http://h:8096/Videos/1/stream?static=true&api_key=SECRET1") ==
        "http://h:8096/Videos/1/stream?static=true&api_key=[REDACTED]");
  CHECK(redact("/Videos/1/sub.srt?ApiKey=SECRET2&x=1") ==
        "/Videos/1/sub.srt?ApiKey=[REDACTED]&x=1");
  CHECK(redact(R"(MediaBrowser Client="jf", Device="pc", Token="SECRET3")") ==
        R"(MediaBrowser Client="jf", Device="pc", Token="[REDACTED]")");
  CHECK(redact(R"({"Username":"bob","Pw":"SECRET4"})") ==
        R"({"Username":"bob","Pw":"[REDACTED]"})");
  CHECK(redact(R"({"AccessToken": "SECRET5", "User":{}})") ==
        R"({"AccessToken": "[REDACTED]", "User":{}})");
  CHECK(redact("http://bob:SECRET6@host:8096/web") ==
        "http://[REDACTED]@host:8096/web");
  CHECK(redact("X-Emby-Token: SECRET7") == "X-Emby-Token: [REDACTED]");
  CHECK(redact("Authorization: Bearer SECRET8") ==
        "Authorization: Bearer [REDACTED]");
  // Ordinary text is untouched.
  CHECK(redact("Authentication response missing token") ==
        "Authentication response missing token");
  CHECK(redact("http://192.168.1.5:8096") == "http://192.168.1.5:8096");
  CHECK(redact("user@example.com") == "user@example.com");
}

TEST_CASE("sensitive keys are recognized", "[unit][logging]") {
  CHECK(jf::is_sensitive_key("password"));
  CHECK(jf::is_sensitive_key("Pw"));
  CHECK(jf::is_sensitive_key("access_token"));
  CHECK(jf::is_sensitive_key("api_key"));
  CHECK(jf::is_sensitive_key("authorization"));
  CHECK_FALSE(jf::is_sensitive_key("user"));
  CHECK_FALSE(jf::is_sensitive_key("server"));
  CHECK_FALSE(jf::is_sensitive_key("item_id"));
}

TEST_CASE("credentials never reach the log file", "[unit][logging]") {
  jf::reset_logging_for_test();
  const auto path = temp_log_path();
  jf::setup_logging(path);
  jf::set_log_level(jf::LogLevel::Debug);

  JF_LOG_INFO("auth", "login_begin", "user", "bob", "password", "SECRET_A");
  JF_LOG_INFO("auth", "token_set", "access_token", "SECRET_B");
  JF_LOG_WARN("player", "sub_add_failed", "url",
              "http://h/Videos/1/Subtitles/0/Stream.srt?api_key=SECRET_C");
  JF_LOG_ERROR("http", "status_error", "err",
               R"(HTTP 400: bad header Token="SECRET_D")");
  JF_LOG_INFO("auth", "connect_submitted", "server",
              "https://bob:SECRET_E@jf.example.org");
  JF_LOG_DEBUG("mpv", "log", "msg",
               "Opening https://h/v?api_key=SECRET_F failed");

  const std::string body = read_file(path);
  CHECK(body.find("SECRET") == std::string::npos);
  CHECK(body.find("user=bob") != std::string::npos);
  CHECK(body.find("password=[REDACTED]") != std::string::npos);
  CHECK(body.find("jf.example.org") != std::string::npos);
}

TEST_CASE("an ERROR dumps the preceding filtered DEBUG lines",
          "[unit][logging]") {
  jf::reset_logging_for_test();
  const auto path = temp_log_path();
  jf::setup_logging(path);
  jf::set_log_level(jf::LogLevel::Info);

  JF_LOG_DEBUG("http", "request", "path", "/Users/Views", "http", 200);
  JF_LOG_INFO("nav", "show_home");
  JF_LOG_ERROR("nav", "load_failed", "op", "home");
  JF_LOG_ERROR("nav", "load_failed", "op", "again");

  const std::string body = read_file(path);
  const auto ctx = body.find("CTX ");
  const auto first_err = body.find("ERROR nav load_failed op=home");
  REQUIRE(ctx != std::string::npos);
  REQUIRE(first_err != std::string::npos);
  CHECK(ctx < first_err);
  CHECK(body.find("DEBUG http request path=/Users/Views") != std::string::npos);
  // Context is consumed: emitted only once.
  CHECK(body.find("CTX ", ctx + 1) == std::string::npos);
}

TEST_CASE("log file rotates at the size limit", "[unit][logging]") {
  jf::reset_logging_for_test();
  const auto path = temp_log_path();
  jf::setup_logging(path);
  jf::set_log_level(jf::LogLevel::Info);

  const std::string filler(1000, 'x');
  for (int i = 0; i < 1500; ++i) {
    JF_LOG_INFO("test", "fill", "data", filler);
  }
  jf::reset_logging_for_test();

  CHECK(fs::exists(path));
  CHECK(fs::exists(fs::path(path.string() + ".1")) == false);  // spdlog naming
  const auto rotated =
      path.parent_path() / (path.stem().string() + ".1" + path.extension().string());
  CHECK(fs::exists(rotated));
  CHECK(fs::file_size(path) <= 1'000'000);
}
