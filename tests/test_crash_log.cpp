#include "infra/crash_log.hpp"
#include "infra/logging.hpp"

#include <catch2/catch_test_macros.hpp>

#include <sys/wait.h>
#include <unistd.h>

#include <chrono>
#include <csignal>
#include <exception>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <stdexcept>
#include <string>

namespace fs = std::filesystem;

namespace {

fs::path fresh_dir() {
  const auto dir =
      fs::temp_directory_path() /
      ("jellyfin-cpp-crash-" +
       std::to_string(
           std::chrono::steady_clock::now().time_since_epoch().count()));
  fs::create_directories(dir);
  return dir;
}

std::string read_file(const fs::path& path) {
  std::ifstream in(path);
  std::ostringstream oss;
  oss << in.rdbuf();
  return oss.str();
}

/** Run @p body in a child process with logging + crash handlers installed. */
template <typename F>
int run_child(const fs::path& log, F body) {
  const pid_t pid = fork();
  if (pid == 0) {
    jf::reset_logging_for_test();
    jf::setup_logging(log);
    jf::install_crash_handlers(log);
    body();
    _exit(0);
  }
  int status = 0;
  waitpid(pid, &status, 0);
  return status;
}

}  // namespace

TEST_CASE("fatal signal writes a crash line with backtrace",
          "[unit][crash]") {
  const auto log = fresh_dir() / "app.log";
  const int status = run_child(log, [] {
    JF_LOG_INFO("nav", "open_item", "id", "abc");
    std::raise(SIGSEGV);
  });
  REQUIRE(WIFSIGNALED(status));
  CHECK(WTERMSIG(status) == SIGSEGV);

  const std::string body = read_file(log);
  CHECK(body.find("INFO nav open_item id=abc") != std::string::npos);
  CHECK(body.find("ERROR app crash signal=SIGSEGV") != std::string::npos);
  CHECK(body.find("frame #0") != std::string::npos);
  CHECK(body.find("ERROR app crash_end") != std::string::npos);
}

TEST_CASE("std::terminate logs the active exception", "[unit][crash]") {
  const auto log = fresh_dir() / "app.log";
  const int status = run_child(log, [] {
    try {
      throw std::runtime_error("boom in callback");
    } catch (...) {
      std::terminate();
    }
  });
  REQUIRE(WIFSIGNALED(status));
  CHECK(WTERMSIG(status) == SIGABRT);

  const std::string body = read_file(log);
  CHECK(body.find("ERROR app terminate err=\"boom in callback\"") !=
        std::string::npos);
  CHECK(body.find("ERROR app crash signal=SIGABRT") != std::string::npos);
}

TEST_CASE("unclean previous run is reported on next start", "[unit][crash]") {
  const auto log = fresh_dir() / "app.log";
  run_child(log, [] { std::raise(SIGSEGV); });  // leaves the run marker
  run_child(log, [] { jf::mark_clean_shutdown(); });
  const int status = run_child(log, [] { jf::mark_clean_shutdown(); });
  CHECK(WIFEXITED(status));

  const std::string body = read_file(log);
  std::size_t count = 0;
  for (auto p = body.find("previous_run_unclean"); p != std::string::npos;
       p = body.find("previous_run_unclean", p + 1)) {
    ++count;
  }
  CHECK(count == 1);  // only the run right after the crash
  CHECK(body.find("INFO app shutdown_clean") != std::string::npos);
}
