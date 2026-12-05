/**
 * @file logging.hpp
 * @brief Structured file logging with JF_LOG_* macros (spdlog backend).
 *
 * Lines append to Paths::log_file() (or a path passed to setup_logging),
 * rotating at ~1 MB with 3 backups. WARNING/ERROR also mirror to stderr.
 * Set JF_LOG_LEVEL=debug for DEBUG lines.
 *
 * Level conventions (the log must let a reader reconstruct the user journey
 * that led to an error or crash):
 *   INFO    - every user intent (click, menu action, navigation, playback
 *             control) and every state transition (login, play start/end).
 *   WARNING - recoverable failures and anything shown to the user as status.
 *   ERROR   - failed operations, error dialogs, crashes. Each ERROR is
 *             preceded by up to 64 recent DEBUG lines ("CTX" prefix) even
 *             when DEBUG output is off.
 * Log IDs and names, never URLs with credentials. Durations use *_ms.
 *
 * Credentials never reach the log: every field whose key looks sensitive
 * (password, token, api_key, ...) is replaced by [REDACTED], and every value
 * and event is scrubbed by redact() (api_key= params, MediaBrowser Token="",
 * JSON "Pw"/"AccessToken", URL user:pass@).
 */
#pragma once

#include <filesystem>
#include <initializer_list>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace jf {

namespace fs = std::filesystem;

enum class LogLevel { Debug = 0, Info = 1, Warning = 2, Error = 3 };

/** Initialize file logging (idempotent). Default path: Paths::log_file(). */
fs::path setup_logging(const fs::path& log_path = {});

/** Current log file path (configured or default). */
fs::path log_path();

/** Minimum level that will be written (default Info; JF_LOG_LEVEL=debug). */
void set_log_level(LogLevel level);
LogLevel log_level();

/** Test-only: clear configured state so setup_logging can re-init. */
void reset_logging_for_test();

/** Random per-process id, also written in the logging_init line. */
const std::string& run_id();

/** Flush buffered output (called on fatal paths). */
void flush_log();

/** True if a field key names a credential (password, token, api_key, ...). */
bool is_sensitive_key(std::string_view key);

/** Remove credentials embedded in free text (URLs, headers, JSON). */
std::string redact(std::string_view text);

/**
 * Structured log write.
 * Line format:
 *   TIMESTAMP LEVEL component event key=value ... @file:line
 */
void log_write(LogLevel level, std::string_view component, std::string_view event,
               std::initializer_list<std::pair<std::string_view, std::string>>
                   fields = {},
               const char* file = nullptr, int line = 0);

void log_write(LogLevel level, std::string_view component, std::string_view event,
               const std::vector<std::pair<std::string, std::string>>& fields,
               const char* file = nullptr, int line = 0);

namespace detail {

inline std::string log_field_value(std::string v) { return v; }
inline std::string log_field_value(const char* v) {
  return v ? std::string(v) : std::string{};
}
inline std::string log_field_value(std::string_view v) {
  return std::string(v);
}
inline std::string log_field_value(bool v) { return v ? "true" : "false"; }
inline std::string log_field_value(int v) { return std::to_string(v); }
inline std::string log_field_value(long v) { return std::to_string(v); }
inline std::string log_field_value(long long v) { return std::to_string(v); }
inline std::string log_field_value(unsigned v) { return std::to_string(v); }
inline std::string log_field_value(unsigned long v) {
  return std::to_string(v);
}
inline std::string log_field_value(unsigned long long v) {
  return std::to_string(v);
}
inline std::string log_field_value(float v) { return std::to_string(v); }
inline std::string log_field_value(double v) { return std::to_string(v); }

inline void append_field_pairs(
    std::vector<std::pair<std::string, std::string>>& /*out*/) {}

template <typename K, typename V, typename... Rest>
void append_field_pairs(std::vector<std::pair<std::string, std::string>>& out,
                        K&& key, V&& val, Rest&&... rest) {
  out.emplace_back(std::string(std::forward<K>(key)),
                   log_field_value(std::forward<V>(val)));
  append_field_pairs(out, std::forward<Rest>(rest)...);
}

template <typename... Args>
std::vector<std::pair<std::string, std::string>> make_fields(Args&&... args) {
  static_assert(sizeof...(Args) % 2 == 0,
                "JF_LOG fields must be key/value pairs");
  std::vector<std::pair<std::string, std::string>> out;
  out.reserve(sizeof...(Args) / 2);
  append_field_pairs(out, std::forward<Args>(args)...);
  return out;
}

inline const char* log_basename(const char* path) {
  if (!path) {
    return "";
  }
  const char* base = path;
  for (const char* p = path; *p; ++p) {
    if (*p == '/' || *p == '\\') {
      base = p + 1;
    }
  }
  return base;
}

}  // namespace detail

}  // namespace jf

// Uses __VA_OPT__ (C++20) so component/event-only calls are valid.
#define JF_LOG_AT(level, component, event, ...)                                \
  do {                                                                         \
    ::jf::log_write(                                                           \
        (level), (component), (event),                                         \
        ::jf::detail::make_fields(__VA_OPT__(__VA_ARGS__)),                    \
        ::jf::detail::log_basename(__FILE__), __LINE__);                       \
  } while (0)

#define JF_LOG_DEBUG(component, event, ...)                                    \
  JF_LOG_AT(::jf::LogLevel::Debug, component, event __VA_OPT__(, ) __VA_ARGS__)
#define JF_LOG_INFO(component, event, ...)                                     \
  JF_LOG_AT(::jf::LogLevel::Info, component, event __VA_OPT__(, ) __VA_ARGS__)
#define JF_LOG_WARN(component, event, ...)                                     \
  JF_LOG_AT(::jf::LogLevel::Warning, component,                                \
            event __VA_OPT__(, ) __VA_ARGS__)
#define JF_LOG_ERROR(component, event, ...)                                    \
  JF_LOG_AT(::jf::LogLevel::Error, component, event __VA_OPT__(, ) __VA_ARGS__)
