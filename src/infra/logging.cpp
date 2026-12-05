#include "infra/logging.hpp"

#include "infra/paths.hpp"

#include <spdlog/logger.h>
#include <spdlog/sinks/rotating_file_sink.h>
#include <spdlog/sinks/stdout_sinks.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <iomanip>
#include <memory>
#include <mutex>
#include <random>
#include <sstream>

#include <unistd.h>

namespace jf {
namespace {

constexpr std::size_t kMaxBytes = 1'000'000;
constexpr std::size_t kBackupCount = 3;
/** DEBUG lines kept in memory (when DEBUG is filtered) and dumped on ERROR. */
constexpr std::size_t kContextLines = 64;
constexpr const char* kRedacted = "[REDACTED]";

std::mutex g_mutex;
bool g_configured = false;
fs::path g_log_path;
LogLevel g_min_level = LogLevel::Info;
std::shared_ptr<spdlog::logger> g_logger;
std::deque<std::string> g_context;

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

spdlog::level::level_enum to_spdlog(LogLevel level) {
  switch (level) {
    case LogLevel::Debug:
      return spdlog::level::debug;
    case LogLevel::Info:
      return spdlog::level::info;
    case LogLevel::Warning:
      return spdlog::level::warn;
    case LogLevel::Error:
      return spdlog::level::err;
  }
  return spdlog::level::info;
}

LogLevel parse_env_level() {
  const char* env = std::getenv("JF_LOG_LEVEL");
  if (!env || env[0] == '\0') {
    return LogLevel::Info;
  }
  std::string v(env);
  for (char& c : v) {
    c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  }
  if (v == "debug" || v == "dbg") {
    return LogLevel::Debug;
  }
  if (v == "warning" || v == "warn") {
    return LogLevel::Warning;
  }
  if (v == "error") {
    return LogLevel::Error;
  }
  return LogLevel::Info;
}

std::string make_run_id() {
  std::random_device rd;
  std::mt19937_64 gen((static_cast<std::uint64_t>(rd()) << 32) ^ rd() ^
                      static_cast<std::uint64_t>(std::chrono::steady_clock::now()
                                                     .time_since_epoch()
                                                     .count()));
  char buf[17];
  std::snprintf(buf, sizeof(buf), "%016llx",
                static_cast<unsigned long long>(gen()));
  return std::string(buf, 12);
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

// ---------------------------------------------------------------------------
// Redaction
// ---------------------------------------------------------------------------

std::string to_lower(std::string_view s) {
  std::string out(s);
  for (char& c : out) {
    c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  }
  return out;
}

bool is_word_char(char c) {
  return std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '-';
}

using Span = std::pair<std::size_t, std::size_t>;  // [begin, end)

/** End of a value that starts at @p pos (quoted or bare). */
Span value_span(const std::string& s, std::size_t pos) {
  if (pos < s.size() && (s[pos] == '"' || s[pos] == '\'')) {
    const char q = s[pos];
    std::size_t end = pos + 1;
    while (end < s.size() && s[end] != q) {
      if (s[end] == '\\' && end + 1 < s.size()) {
        ++end;
      }
      ++end;
    }
    return {pos + 1, end};
  }
  std::size_t end = pos;
  while (end < s.size()) {
    const char c = s[end];
    if (c == '&' || c == ' ' || c == '\t' || c == '\n' || c == '\r' ||
        c == '"' || c == '\'' || c == ',' || c == ';' || c == '#' ||
        c == ')' || c == ']' || c == '}' || c == '>') {
      break;
    }
    ++end;
  }
  return {pos, end};
}

constexpr std::array<std::string_view, 11> kSecretNames = {
    "api_key",  "apikey",   "access_token", "accesstoken",
    "token",    "password", "passwd",       "pw",
    "secret",   "x-emby-token", "x-mediabrowser-token"};

/** name=value / name: value / "name": "value" for every secret name. */
void collect_named_secrets(const std::string& lower, std::vector<Span>& spans) {
  for (std::string_view name : kSecretNames) {
    std::size_t from = 0;
    while (true) {
      const std::size_t hit = lower.find(name, from);
      if (hit == std::string::npos) {
        break;
      }
      from = hit + 1;
      // Whole-word match only (so "pw" does not match "pwd_dir" or "npw").
      if (hit > 0 && is_word_char(lower[hit - 1])) {
        continue;
      }
      std::size_t p = hit + name.size();
      if (p < lower.size() && is_word_char(lower[p])) {
        continue;
      }
      if (p < lower.size() && (lower[p] == '"' || lower[p] == '\'')) {
        ++p;  // closing quote of a JSON key
      }
      while (p < lower.size() && lower[p] == ' ') {
        ++p;
      }
      if (p >= lower.size() || (lower[p] != '=' && lower[p] != ':')) {
        continue;
      }
      ++p;
      while (p < lower.size() && lower[p] == ' ') {
        ++p;
      }
      const Span v = value_span(lower, p);
      if (v.second > v.first) {
        spans.push_back(v);
      }
    }
  }
}

/** "Bearer <token>" and "MediaBrowser ... Token=..." are covered above; this
 *  catches bare bearer tokens. */
void collect_bearer(const std::string& lower, std::vector<Span>& spans) {
  std::size_t from = 0;
  while (true) {
    const std::size_t hit = lower.find("bearer ", from);
    if (hit == std::string::npos) {
      return;
    }
    from = hit + 1;
    const Span v = value_span(lower, hit + 7);
    if (v.second > v.first) {
      spans.push_back(v);
    }
  }
}

/** scheme://user:pass@host -> scheme://[REDACTED]@host */
void collect_userinfo(const std::string& s, std::vector<Span>& spans) {
  std::size_t from = 0;
  while (true) {
    const std::size_t hit = s.find("://", from);
    if (hit == std::string::npos) {
      return;
    }
    const std::size_t start = hit + 3;
    from = start;
    std::size_t end = start;
    std::size_t at = std::string::npos;
    while (end < s.size()) {
      const char c = s[end];
      if (c == '/' || c == '?' || c == '#' || c == ' ' || c == '"' ||
          c == '\'' || c == '\n' || c == '\t') {
        break;
      }
      if (c == '@') {
        at = end;
      }
      ++end;
    }
    if (at != std::string::npos && at > start) {
      spans.emplace_back(start, at);
    }
  }
}

}  // namespace

bool is_sensitive_key(std::string_view key) {
  const std::string k = to_lower(key);
  static constexpr std::array<std::string_view, 8> kExact = {
      "pw", "pass", "auth", "authorization", "cookie", "set-cookie",
      "credentials", "creds"};
  for (auto e : kExact) {
    if (k == e) {
      return true;
    }
  }
  static constexpr std::array<std::string_view, 6> kContains = {
      "password", "passwd", "token", "api_key", "apikey", "secret"};
  for (auto c : kContains) {
    if (k.find(c) != std::string::npos) {
      return true;
    }
  }
  return false;
}

std::string redact(std::string_view text) {
  if (text.empty()) {
    return {};
  }
  const std::string original(text);
  const std::string lower = to_lower(text);
  std::vector<Span> spans;
  collect_named_secrets(lower, spans);
  collect_bearer(lower, spans);
  collect_userinfo(original, spans);
  if (spans.empty()) {
    return original;
  }
  std::sort(spans.begin(), spans.end());
  std::string out;
  out.reserve(original.size());
  std::size_t pos = 0;
  for (const auto& [b, e] : spans) {
    if (e <= pos) {
      continue;  // already covered by an overlapping span
    }
    const std::size_t begin = std::max(b, pos);
    out.append(original, pos, begin - pos);
    out += kRedacted;
    pos = e;
  }
  out.append(original, pos, std::string::npos);
  return out;
}

namespace {

std::string format_line(
    LogLevel level, std::string_view component, std::string_view event,
    const std::vector<std::pair<std::string, std::string>>& fields,
    const char* file, int line) {
  std::ostringstream oss;
  oss << timestamp_ms() << ' ' << level_name(level) << ' ' << component << ' '
      << redact(event);
  for (const auto& [k, v] : fields) {
    oss << ' ' << k << '='
        << (is_sensitive_key(k) ? std::string(kRedacted)
                                : escape_value(redact(v)));
  }
  if (file && file[0] != '\0') {
    oss << " @" << file;
    if (line > 0) {
      oss << ':' << line;
    }
  }
  return oss.str();
}

}  // namespace

fs::path setup_logging(const fs::path& log_path_arg) {
  std::lock_guard<std::mutex> lock(g_mutex);
  if (g_configured) {
    return g_log_path;
  }
  g_log_path = log_path_arg.empty() ? Paths::log_file() : log_path_arg;
  g_min_level = parse_env_level();
  std::error_code ec;
  fs::create_directories(g_log_path.parent_path(), ec);

  std::vector<spdlog::sink_ptr> sinks;
  try {
    auto file_sink = std::make_shared<spdlog::sinks::rotating_file_sink_mt>(
        g_log_path.string(), kMaxBytes, kBackupCount);
    file_sink->set_level(spdlog::level::trace);
    sinks.push_back(std::move(file_sink));
  } catch (const spdlog::spdlog_ex& exc) {
    std::fprintf(stderr, "jellyfin-cpp: cannot open log %s: %s\n",
                 g_log_path.string().c_str(), exc.what());
  }
  auto err_sink = std::make_shared<spdlog::sinks::stderr_sink_mt>();
  err_sink->set_level(spdlog::level::warn);
  sinks.push_back(std::move(err_sink));

  // Not registered globally: a private logger avoids clashing with any
  // library that also uses spdlog's default registry.
  g_logger = std::make_shared<spdlog::logger>("jf", sinks.begin(), sinks.end());
  g_logger->set_pattern("%v");  // lines are fully formatted by format_line
  g_logger->set_level(spdlog::level::trace);
  g_logger->flush_on(spdlog::level::trace);  // every line survives a crash
  g_context.clear();
  g_configured = true;

  g_logger->info("{} INFO app logging_init path={} min_level={} run_id={} pid={}",
                 timestamp_ms(), escape_value(g_log_path.string()),
                 level_name(g_min_level), run_id(),
                 static_cast<long>(::getpid()));
  return g_log_path;
}

fs::path log_path() {
  std::lock_guard<std::mutex> lock(g_mutex);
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

const std::string& run_id() {
  static const std::string id = make_run_id();
  return id;
}

void flush_log() {
  std::lock_guard<std::mutex> lock(g_mutex);
  if (g_logger) {
    g_logger->flush();
  }
}

void reset_logging_for_test() {
  std::lock_guard<std::mutex> lock(g_mutex);
  if (g_logger) {
    g_logger->flush();
  }
  g_logger.reset();
  g_configured = false;
  g_log_path.clear();
  g_context.clear();
  g_min_level = LogLevel::Info;
}

void log_write(LogLevel level, std::string_view component, std::string_view event,
               const std::vector<std::pair<std::string, std::string>>& fields,
               const char* file, int line) {
  std::lock_guard<std::mutex> lock(g_mutex);
  if (!g_configured || !g_logger) {
    return;
  }
  const bool enabled = static_cast<int>(level) >= static_cast<int>(g_min_level);
  if (!enabled && level != LogLevel::Debug) {
    return;
  }
  std::string text = format_line(level, component, event, fields, file, line);
  if (!enabled) {
    // Filtered DEBUG: keep as context for the next ERROR.
    g_context.push_back(std::move(text));
    if (g_context.size() > kContextLines) {
      g_context.pop_front();
    }
    return;
  }
  if (level == LogLevel::Error && !g_context.empty()) {
    for (const auto& ctx : g_context) {
      g_logger->log(spdlog::level::debug, "CTX {}", ctx);
    }
    g_context.clear();
  }
  g_logger->log(to_spdlog(level), "{}", text);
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

}  // namespace jf
