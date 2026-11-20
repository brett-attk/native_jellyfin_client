#include "infra/logging.hpp"

#include "infra/paths.hpp"

#include <chrono>
#include <cstdlib>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <mutex>
#include <sstream>

namespace jf {
namespace {

constexpr std::uintmax_t kMaxBytes = 1'000'000;
constexpr int kBackupCount = 3;

std::mutex g_mutex;
bool g_configured = false;
fs::path g_log_path;
LogLevel g_min_level = LogLevel::Info;

const char* level_name(LogLevel level) {
  switch (level) {
    case LogLevel::Debug:
      return "DEBUG";
    case LogLevel::Info:
      return "INFO";
    case LogLevel::Warning:
      return "WARNING";
    case LogLevel::Error:
      return "ERROR";
  }
  return "INFO";
}

LogLevel parse_env_level() {
  const char* env = std::getenv("JF_LOG_LEVEL");
  if (!env || env[0] == '\0') {
    return LogLevel::Info;
  }
  std::string v(env);
  for (char& c : v) {
    if (c >= 'A' && c <= 'Z') {
      c = static_cast<char>(c - 'A' + 'a');
    }
  }
  if (v == "debug" || v == "dbg") {
    return LogLevel::Debug;
  }
  if (v == "info") {
    return LogLevel::Info;
  }
  if (v == "warning" || v == "warn") {
    return LogLevel::Warning;
  }
  if (v == "error") {
    return LogLevel::Error;
  }
  return LogLevel::Info;
}

std::string timestamp_ms() {
  using clock = std::chrono::system_clock;
  const auto now = clock::now();
  const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                      now.time_since_epoch()) %
                  1000;
  const std::time_t t = clock::to_time_t(now);
  std::tm tm{};
  localtime_r(&t, &tm);
  std::ostringstream oss;
  oss << std::put_time(&tm, "%Y-%m-%d %H:%M:%S") << '.' << std::setfill('0')
      << std::setw(3) << ms.count();
  return oss.str();
}

std::string escape_value(std::string_view raw) {
  bool needs_quote = raw.empty();
  for (char c : raw) {
    if (c == ' ' || c == '"' || c == '=' || c == '\n' || c == '\r' ||
        c == '\t') {
      needs_quote = true;
      break;
    }
  }
  if (!needs_quote) {
    return std::string(raw);
  }
  std::string out;
  out.reserve(raw.size() + 2);
  out.push_back('"');
  for (char c : raw) {
    if (c == '"' || c == '\\') {
      out.push_back('\\');
      out.push_back(c);
    } else if (c == '\n') {
      out += "\\n";
    } else if (c == '\r') {
      out += "\\r";
    } else if (c == '\t') {
      out += "\\t";
    } else {
      out.push_back(c);
    }
  }
  out.push_back('"');
  return out;
}

void rotate_if_needed(const fs::path& path) {
  std::error_code ec;
  if (!fs::exists(path, ec)) {
    return;
  }
  const auto size = fs::file_size(path, ec);
  if (ec || size < kMaxBytes) {
    return;
  }
  for (int i = kBackupCount - 1; i >= 1; --i) {
    const fs::path src = path.string() + "." + std::to_string(i);
    const fs::path dst = path.string() + "." + std::to_string(i + 1);
    if (fs::exists(src, ec)) {
      fs::rename(src, dst, ec);
    }
  }
  const fs::path first = path.string() + ".1";
  fs::rename(path, first, ec);
}

std::string format_line(
    LogLevel level, std::string_view component, std::string_view event,
    const std::vector<std::pair<std::string, std::string>>& fields,
    const char* file, int line) {
  std::ostringstream oss;
  oss << timestamp_ms() << ' ' << level_name(level) << ' ' << component << ' '
      << event;
  for (const auto& [k, v] : fields) {
    oss << ' ' << k << '=' << escape_value(v);
  }
  if (file && file[0] != '\0') {
    oss << " @" << file;
    if (line > 0) {
      oss << ':' << line;
    }
  }
  return oss.str();
}

void emit_line(LogLevel level, const std::string& line) {
  std::lock_guard<std::mutex> lock(g_mutex);
  if (!g_configured) {
    return;
  }
  rotate_if_needed(g_log_path);
  {
    std::ofstream out(g_log_path, std::ios::app);
    if (out) {
      out << line << '\n';
    }
  }
  if (level >= LogLevel::Warning) {
    std::cerr << line << '\n';
  }
}

}  // namespace

fs::path setup_logging(const fs::path& log_path_arg) {
  std::lock_guard<std::mutex> lock(g_mutex);
  if (g_configured) {
    return g_log_path.empty()
               ? (log_path_arg.empty() ? Paths::log_file() : log_path_arg)
               : g_log_path;
  }
  g_log_path = log_path_arg.empty() ? Paths::log_file() : log_path_arg;
  g_min_level = parse_env_level();
  std::error_code ec;
  fs::create_directories(g_log_path.parent_path(), ec);
  g_configured = true;
  {
    std::ofstream out(g_log_path, std::ios::app);
    if (out) {
      out << timestamp_ms() << " INFO app logging_init path="
          << escape_value(g_log_path.string())
          << " min_level=" << level_name(g_min_level) << '\n';
    }
  }
  return g_log_path;
}

fs::path log_path() {
  return g_log_path.empty() ? Paths::log_file() : g_log_path;
}

void set_log_level(LogLevel level) {
  std::lock_guard<std::mutex> lock(g_mutex);
  g_min_level = level;
}

LogLevel log_level() {
  std::lock_guard<std::mutex> lock(g_mutex);
  return g_min_level;
}

void reset_logging_for_test() {
  std::lock_guard<std::mutex> lock(g_mutex);
  g_configured = false;
  g_log_path.clear();
  g_min_level = LogLevel::Info;
}

void log_write(LogLevel level, std::string_view component, std::string_view event,
               const std::vector<std::pair<std::string, std::string>>& fields,
               const char* file, int line) {
  LogLevel min_level;
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    min_level = g_min_level;
  }
  if (static_cast<int>(level) < static_cast<int>(min_level)) {
    return;
  }
  emit_line(level, format_line(level, component, event, fields, file, line));
}

void log_write(
    LogLevel level, std::string_view component, std::string_view event,
    std::initializer_list<std::pair<std::string_view, std::string>> fields,
    const char* file, int line) {
  std::vector<std::pair<std::string, std::string>> converted;
  converted.reserve(fields.size());
  for (const auto& [k, v] : fields) {
    converted.emplace_back(std::string(k), v);
  }
  log_write(level, component, event, converted, file, line);
}

void log_info(const std::string& message) {
  log_write(LogLevel::Info, "app", "msg", {{"text", message}});
}

void log_warning(const std::string& message) {
  log_write(LogLevel::Warning, "app", "msg", {{"text", message}});
}

void log_error(const std::string& message) {
  log_write(LogLevel::Error, "app", "msg", {{"text", message}});
}

void log_exception(const std::string& message) {
  log_write(LogLevel::Error, "app", "exception", {{"err", message}});
}

}  // namespace jf
