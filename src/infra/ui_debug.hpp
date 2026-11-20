/**
 * @file ui_debug.hpp
 * @brief Optional on-widget id badges (Developer → Debug Mode).
 */
#pragma once

#include <string>

#include <gtkmm.h>

namespace jf {

/**
 * UI debug overlays for agent collaboration.
 *
 * When enabled (Developer → Debug Mode), each tagged widget paints a badge with
 * its stable id (e.g. "nav.home", "library.card.<itemId>"). Refer to these ids
 * when describing UI changes so the agent targets the same component.
 *
 * Call UiDebug::tag() when constructing widgets. Call UiDebug::refresh(root)
 * after toggling debug mode or rebuilding dynamic content.
 */
class UiDebug {
 public:
  /** Attach a stable identifier to @p widget (overwrites any previous id). */
  static void tag(Gtk::Widget& widget, const std::string& id);

  /** Return the id for @p widget, or empty if untagged. */
  static std::string id_of(const Gtk::Widget& widget);

  static void set_enabled(bool enabled);
  static bool enabled();

  /**
   * Ensure draw hooks exist under @p root, auto-tag remaining interactive
   * widgets, and queue redraws so badges match the current enabled state.
   */
  static void refresh(Gtk::Widget& root);
};

}  // namespace jf
