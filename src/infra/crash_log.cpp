#include "infra/crash_log.hpp"

#include "infra/logging.hpp"

#include <glib.h>

#include <execinfo.h>
#include <fcntl.h>
#include <signal.h>
#include <unistd.h>

#include <cstring>
#include <ctime>
#include <exception>
#include <fstream>
#include <string>

namespace jf {
namespace {

namespace fs = std::filesystem;

// Everything the signal handler touches is prepared ahead of time.
char g_log_file[4096] = {};
char g_run_id[32] = {};
long g_gmtoff = 0;
fs::path g_marker;
alignas(16) char g_altstack[64 * 1024];

constexpr int kSignals[] = {SIGSEGV, SIGABRT, SIGBUS, SIGFPE, SIGILL};

const char* signal_name(int sig) {
  switch (sig) {
    case SIGSEGV:
      return "SIGSEGV";
    case SIGABRT:
      return "SIGABRT";
    case SIGBUS:
      return "SIGBUS";
    case SIGFPE:
      return "SIGFPE";
    case SIGILL:
      return "SIGILL";
  }
  return "SIGNAL";
}

// --- async-signal-safe output helpers -----------------------------------

void put(int fd, const char* s) {
  std::size_t len = 0;
  while (s[len]) {
    ++len;
  }
  while (len > 0) {
    const ssize_t n = ::write(fd, s, len);
    if (n <= 0) {
      return;
    }
    s += n;
    len -= static_cast<std::size_t>(n);
  }
}

void put_num(int fd, long long v, int width = 0) {
  char buf[24];
  int i = 0;
  const bool neg = v < 0;
  unsigned long long u = neg ? 0ULL - static_cast<unsigned long long>(v)
                             : static_cast<unsigned long long>(v);
  do {
    buf[i++] = static_cast<char>('0' + u % 10);
    u /= 10;
  } while (u > 0 && i < 22);
  while (i < width && i < 22) {
    buf[i++] = '0';
  }
  if (neg) {
    buf[i++] = '-';
  }
  char out[24];
  int j = 0;
  while (i > 0) {
    out[j++] = buf[--i];
  }
  out[j] = '\0';
  put(fd, out);
}

/** Local timestamp "YYYY-MM-DD HH:MM:SS.mmm" without localtime(). */
void put_timestamp(int fd) {
  timespec ts{};
  ::clock_gettime(CLOCK_REALTIME, &ts);
  long long secs = static_cast<long long>(ts.tv_sec) + g_gmtoff;
  long long days = secs / 86400;
  long long rem = secs % 86400;
  if (rem < 0) {
    rem += 86400;
    --days;
  }
  // Civil-from-days (Howard Hinnant).
  days += 719468;
  const long long era = (days >= 0 ? days : days - 146096) / 146097;
  const long long doe = days - era * 146097;
  const long long yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
  long long y = yoe + era * 400;
  const long long doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
  const long long mp = (5 * doy + 2) / 153;
  const long long d = doy - (153 * mp + 2) / 5 + 1;
  const long long m = mp < 10 ? mp + 3 : mp - 9;
  if (m <= 2) {
    ++y;
  }
  put_num(fd, y, 4);
  put(fd, "-");
  put_num(fd, m, 2);
  put(fd, "-");
  put_num(fd, d, 2);
  put(fd, " ");
  put_num(fd, rem / 3600, 2);
  put(fd, ":");
  put_num(fd, (rem / 60) % 60, 2);
  put(fd, ":");
  put_num(fd, rem % 60, 2);
  put(fd, ".");
  put_num(fd, ts.tv_nsec / 1'000'000, 3);
}

void crash_handler(int sig, siginfo_t* info, void* /*ctx*/) {
  // open() (not a cached fd) so the line lands in the current file even
  // after log rotation.
  const int fd = ::open(g_log_file, O_WRONLY | O_APPEND | O_CREAT | O_CLOEXEC,
                        0644);
  const int out = fd >= 0 ? fd : STDERR_FILENO;
  put_timestamp(out);
  put(out, " ERROR app crash signal=");
  put(out, signal_name(sig));
  put(out, " code=");
  put_num(out, info ? info->si_code : 0);
  put(out, " run_id=");
  put(out, g_run_id);
  put(out, " pid=");
  put_num(out, ::getpid());
  put(out, "\n");

  void* frames[64];
  const int n = ::backtrace(frames, 64);
  for (int i = 0; i < n; ++i) {
    put(out, "  frame #");
    put_num(out, i);
    put(out, " ");
    ::backtrace_symbols_fd(&frames[i], 1, out);
  }
  put_timestamp(out);
  put(out, " ERROR app crash_end frames=");
  put_num(out, n);
  put(out, "\n");
  if (fd >= 0) {
    ::close(fd);
    // Short note on the terminal as well.
    put(STDERR_FILENO, "jellyfin-cpp: fatal signal ");
    put(STDERR_FILENO, signal_name(sig));
    put(STDERR_FILENO, ", details in ");
    put(STDERR_FILENO, g_log_file);
    put(STDERR_FILENO, "\n");
  }

  // Default action (core dump / exit status) as if we were never here.
  struct sigaction dfl {};
  dfl.sa_handler = SIG_DFL;
  sigemptyset(&dfl.sa_mask);
  ::sigaction(sig, &dfl, nullptr);
  ::raise(sig);
}

[[noreturn]] void terminate_handler() {
  std::string what = "unknown";
  if (auto exc = std::current_exception()) {
    try {
      std::rethrow_exception(exc);
    } catch (const std::exception& e) {
      what = e.what();
    } catch (...) {
      what = "non-std exception";
    }
  } else {
    what = "terminate without active exception";
  }
  JF_LOG_ERROR("app", "terminate", "err", what);
  flush_log();
  std::abort();  // SIGABRT handler then writes the backtrace.
}

GLogWriterOutput glib_writer(GLogLevelFlags level, const GLogField* fields,
                             gsize n_fields, gpointer user_data) {
  const bool is_error = (level & (G_LOG_LEVEL_ERROR | G_LOG_LEVEL_CRITICAL)) != 0;
  const bool is_warning = (level & G_LOG_LEVEL_WARNING) != 0;
  if (is_error || is_warning) {
    std::string domain = "glib";
    std::string message;
    for (gsize i = 0; i < n_fields; ++i) {
      if (std::strcmp(fields[i].key, "GLIB_DOMAIN") == 0 && fields[i].value) {
        domain = fields[i].length < 0
                     ? std::string(static_cast<const char*>(fields[i].value))
                     : std::string(static_cast<const char*>(fields[i].value),
                                   static_cast<std::size_t>(fields[i].length));
      } else if (std::strcmp(fields[i].key, "MESSAGE") == 0 && fields[i].value) {
        message = fields[i].length < 0
                      ? std::string(static_cast<const char*>(fields[i].value))
                      : std::string(static_cast<const char*>(fields[i].value),
                                    static_cast<std::size_t>(fields[i].length));
      }
    }
    if (is_error) {
      JF_LOG_ERROR("glib", "critical", "domain", domain, "msg", message);
    } else {
      JF_LOG_WARN("glib", "warning", "domain", domain, "msg", message);
    }
  }
  return g_log_writer_default(level, fields, n_fields, user_data);
}

void check_and_write_marker() {
  std::error_code ec;
  if (fs::exists(g_marker, ec)) {
    std::string prev;
    {
      std::ifstream in(g_marker);
      std::getline(in, prev);
    }
    JF_LOG_WARN("app", "previous_run_unclean", "prev_run_id", prev);
  }
  std::ofstream out(g_marker, std::ios::trunc);
  if (out) {
    out << run_id() << '\n';
  }
}

}  // namespace

void install_crash_handlers(const fs::path& log_file) {
  std::strncpy(g_log_file, log_file.c_str(), sizeof(g_log_file) - 1);
  std::strncpy(g_run_id, run_id().c_str(), sizeof(g_run_id) - 1);
  {
    const std::time_t now = std::time(nullptr);
    std::tm tm{};
    localtime_r(&now, &tm);
    g_gmtoff = tm.tm_gmtoff;
  }
  // backtrace() may allocate on first use; do it now, not in the handler.
  void* warm[2];
  ::backtrace(warm, 2);

  stack_t ss{};
  ss.ss_sp = g_altstack;
  ss.ss_size = sizeof(g_altstack);
  ::sigaltstack(&ss, nullptr);

  struct sigaction sa {};
  sa.sa_sigaction = crash_handler;
  sigemptyset(&sa.sa_mask);
  sa.sa_flags = SA_SIGINFO | SA_ONSTACK | SA_RESETHAND;
  for (int sig : kSignals) {
    ::sigaction(sig, &sa, nullptr);
  }

  std::set_terminate(terminate_handler);
  g_log_set_writer_func(glib_writer, nullptr, nullptr);

  g_marker = log_file.parent_path() / "running.marker";
  check_and_write_marker();
}

void mark_clean_shutdown() {
  if (g_marker.empty()) {
    return;
  }
  std::error_code ec;
  fs::remove(g_marker, ec);
  JF_LOG_INFO("app", "shutdown_clean");
}

}  // namespace jf
