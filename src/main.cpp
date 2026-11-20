/**
 * @file main.cpp
 * @brief Process entry: locale / GDK backend, logging, then GTK app loop.
 */
#include "app.hpp"
#include "infra/logging.hpp"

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
  JF_LOG_INFO("app", "start", "log_path", log_file.string(), "version",
              JF_CPP_VERSION);

  try {
    const int rc = jf::run_app(argc, argv);
    JF_LOG_INFO("app", "exit", "code", rc);
    return rc;
  } catch (const std::exception& exc) {
    JF_LOG_ERROR("app", "fatal", "err", exc.what());
    std::cerr << "Fatal: " << exc.what() << '\n';
    return 1;
  }
}
