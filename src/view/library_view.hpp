/**
 * @file library_view.hpp
 * @brief Lazy portrait-card grid for libraries, search, and detail children.
 *
 * Realizes only viewport + overscan rows (lazy VStack). Primary art loads for
 * realized cards; missing art shows an “Image not found” placeholder.
 * Scroll position is remembered across map/unmap (detail / player).
 */
#pragma once

#include "infra/image_loader.hpp"
#include "jellyfin/models.hpp"

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include <gtkmm.h>

namespace jf {

/**
 * Single reusable library page (page.library) and detail child grid.
 *
 * Lazy VStack: a vertical stack with top/bottom spacers and only the rows
 * near the viewport realized. Each row is a horizontal strip of fixed-size
 * cards. Off-screen rows are not widgets; primary art loads only for realized
 * cards (ImageLoader memory/disk cache rehydrates on scroll-back).
 */
class LibraryView : public Gtk::Box {
 public:
  using ItemCb = std::function<void(const api::MediaItem&)>;

  LibraryView();

  void set_heading(const std::string& text);
  void set_items(const std::vector<api::MediaItem>& items,
                 const std::function<std::string(const api::MediaItem&)>&
                     image_url_for);
  void set_item_activated(ItemCb cb) { on_item_ = std::move(cb); }
  void set_status(const std::string& text);

  /** Lazy VStack root (for tests / debug). */
  Gtk::Box& layout() { return stack_; }
  const Gtk::Box& layout() const { return stack_; }

  /** Currently realized card widgets (viewport + overscan rows only). */
  const std::vector<Gtk::Widget*>& cards() const { return card_ptrs_; }

  int columns() const { return columns_; }
  std::size_t item_count() const { return items_.size(); }
  std::size_t realized_count() const { return active_.size(); }
  int visible_first_row() const { return visible_first_row_; }
  int visible_last_row() const { return visible_last_row_; }
  double saved_scroll_y() const { return saved_scroll_y_; }

  /** Test helper: set scroll offset and sync realized rows. */
  void set_scroll_y_for_test(double y);

 private:
  struct ItemData {
    api::MediaItem item;
    std::string image_url;
  };

  struct Card {
    std::unique_ptr<Gtk::Button> widget;
    Gtk::Image* image = nullptr;
    Gtk::Label* title = nullptr;
    std::size_t item_index = static_cast<std::size_t>(-1);
    std::string image_url;
    std::shared_ptr<std::atomic<bool>> has_art =
        std::make_shared<std::atomic<bool>>(false);
    std::shared_ptr<std::atomic<std::uint64_t>> bind_token =
        std::make_shared<std::atomic<std::uint64_t>>(0);
  };

  struct LazyRow {
    std::unique_ptr<Gtk::Box> box;
    int row_index = -1;
  };

  void clear_items();
  void clear_realized();
  void schedule_viewport_sync();
  void sync_viewport();
  void remember_scroll();
  void restore_scroll();
  void release_card(std::unique_ptr<Card> card);
  std::unique_ptr<Card> acquire_card();
  void bind_card(Card& card, std::size_t index);
  void request_card_image(Card& card);
  int columns_for_width(int width) const;
  int row_stride() const;
  int content_height(int cols) const;
  int content_width(int cols) const;
  int total_rows(int cols) const;
  std::unique_ptr<Card> make_card_widget();

  Gtk::Label heading_;
  Gtk::Label status_;
  Gtk::ScrolledWindow scroll_;
  Gtk::Box stack_{Gtk::ORIENTATION_VERTICAL, 0};
  Gtk::Box top_pad_{Gtk::ORIENTATION_VERTICAL, 0};
  Gtk::Box bottom_pad_{Gtk::ORIENTATION_VERTICAL, 0};
  std::vector<LazyRow> rows_;

  std::vector<ItemData> items_;
  std::unordered_map<std::size_t, std::unique_ptr<Card>> active_;
  std::vector<std::unique_ptr<Card>> pool_;
  std::vector<Gtk::Widget*> card_ptrs_;

  ItemCb on_item_;
  ImageLoader::Generation image_gen_ = ImageLoader::make_generation();
  int columns_ = 0;
  int visible_first_row_ = 0;
  int visible_last_row_ = -1;
  /** Scroll offset to restore after leaving detail/player and returning. */
  double saved_scroll_y_ = 0.0;
  bool restoring_scroll_ = false;
  bool pending_scroll_restore_ = false;

  sigc::connection allocate_conn_;
  sigc::connection scroll_conn_;
  sigc::connection map_conn_;
  sigc::connection unmap_conn_;
  sigc::connection sync_conn_;
};

}  // namespace jf
