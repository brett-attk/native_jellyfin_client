/**
 * @file crash_log.hpp
 * @brief Make fatal failures visible in the app log.
 *
 * - Fatal signals (SEGV, ABRT, BUS, FPE, ILL) write `ERROR app crash` plus a
 *   backtrace straight to the log file (async-signal-safe), then re-raise.
 * - std::terminate logs `ERROR app terminate` with the active exception.
 * - GLib/GTK warnings and criticals are copied into the log (component glib).
 * - A run marker detects a previous run that never shut down cleanly and
 *   logs `WARNING app previous_run_unclean` on the next start.
 *
 * Call install_crash_handlers() right after setup_logging(), and
 * mark_clean_shutdown() just before a normal exit.
 */
#pragma once

#include <filesystem>

namespace jf {

/** Install handlers. @p log_file is where crash lines are appended. */
void install_crash_handlers(const std::filesystem::path& log_file);

/** Remove the run marker so the next start does not report a crash. */
void mark_clean_shutdown();

}  // namespace jf
