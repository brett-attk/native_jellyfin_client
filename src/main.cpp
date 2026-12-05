/**
 * @file main.cpp
 * @brief Process entry: locale / GDK backend, logging, then GTK app loop.
 */
#include "app.hpp"
#include "infra/crash_log.hpp"
#include "infra/logging.hpp"

#include <curl/curl.h>
#include <gtk/gtk.h>
#include <mpv/client.h>
#include <unistd.h>

#include <clocale>
#include <cstdlib>
#include <iostream>

int main(int argc, char** argv) {
  // Prefer X11 so mpv can embed via window id (needed under Wayland).
  setenv("GDK_BACKEND", "x11", 0);
  // libmpv requires the C numeric locale.
  setenv("LC_NUMERIC", "C", 1);
  setlocale(LC_NUMERIC, "C");

  const auto log_file = jf::setup_logging();
  jf::install_crash_handlers(log_file);
  const auto env_or = [](const char* name) {
    const char* v = std::getenv(name);
    return std::string(v ? v : "");
  };
  const unsigned long mpv_api = mpv_client_api_version();
  JF_LOG_INFO("app", "start", "version", JF_CPP_VERSION, "run_id",
              jf::run_id(), "pid", static_cast<long>(getpid()), "log_path",
              log_file.string(), "gtk",
              std::to_string(gtk_get_major_version()) + "." +
                  std::to_string(gtk_get_minor_version()) + "." +
                  std::to_string(gtk_get_micro_version()),
              "mpv_api",
              std::to_string(mpv_api >> 16) + "." +
                  std::to_string(mpv_api & 0xffff),
              "curl", curl_version_info(CURLVERSION_NOW)->version,
              "gdk_backend", env_or("GDK_BACKEND"), "session_type",
              env_or("XDG_SESSION_TYPE"), "desktop",
              env_or("XDG_CURRENT_DESKTOP"));

  try {
    const int rc = jf::run_app(argc, argv);
    JF_LOG_INFO("app", "exit", "code", rc);
    jf::mark_clean_shutdown();
    return rc;
  } catch (const std::exception& exc) {
    JF_LOG_ERROR("app", "fatal", "err", exc.what());
    std::cerr << "Fatal: " << exc.what() << '\n';
    return 1;
  }
}
