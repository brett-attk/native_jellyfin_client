/**
 * @file image_loader.hpp
 * @brief Async primary-image download with memory + disk cache.
 *
 * Used by LibraryView (and DetailView’s child grid) so posters load off the
 * UI thread and survive scroll-away / scroll-back via cache.
 */
#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>

#include <gtkmm.h>

namespace jf {

/**
 * Background image fetch with memory + disk cache.
 * Callbacks always run on the GTK main loop. Pass a generation token so
 * callers can ignore results after the UI that requested them is gone.
 *
 * Duplicate URLs coalesce onto one in-flight fetch. Requests are never
 * dropped for queue size — large libraries enqueue fully and complete async.
 */
class ImageLoader {
 public:
  using DoneCb = std::function<void(Glib::RefPtr<Gdk::Pixbuf>)>;

  /** Bump to invalidate in-flight loads tied to a view generation. */
  using Generation = std::shared_ptr<std::atomic<std::uint64_t>>;

  static Generation make_generation();

  /**
   * Load (or cache-hit) an image. If @p generation is set, the callback runs
   * only when generation->load() == @p expected_gen at completion time.
   */
  static void load_url(const std::string& url, int max_width, DoneCb done,
                       Generation generation = {},
                       std::uint64_t expected_gen = 0);

  /** Drop memory cache entries (disk cache retained). */
  static void clear_memory_cache();
};

}  // namespace jf
