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
