/**
 * @file detail_view.hpp
 * @brief Item detail page: poster, metadata, Play, and child card grid.
 *
 * Children (seasons, episodes, collection members) use the same LibraryView
 * portrait cards as the library page, including primary-image loading.
 */
#pragma once

#include "infra/image_loader.hpp"
#include "jellyfin/models.hpp"
#include "view/library_view.hpp"

#include <functional>
#include <string>
#include <vector>

#include <gtkmm.h>

namespace jf {

class DetailView : public Gtk::Box {
 public:
  using PlayCb = std::function<void(const api::MediaItem&)>;
  using OpenCb = std::function<void(const api::MediaItem&)>;
  using ImageUrlFn = std::function<std::string(const api::MediaItem&)>;

  DetailView();

  void set_item(const api::MediaItem& item, const std::string& image_url);
  /**
   * Child grid uses the same portrait cards / lazy layout as page.library.
   * Pass @p image_url_for so season/episode primary art loads like library.
   * Pass heading "Loading…" for an in-progress fetch; empty children + empty
   * heading hides the grid (e.g. movie detail).
   */
  void set_children(const std::vector<api::MediaItem>& children,
                    const std::string& heading,
                    const ImageUrlFn& image_url_for = {});
  void set_play_handler(PlayCb cb) { on_play_ = std::move(cb); }
  void set_child_handler(OpenCb cb) { on_child_ = std::move(cb); }
  void set_back_handler(std::function<void()> cb) { on_back_ = std::move(cb); }

  const api::MediaItem& current_item() const { return current_; }
  const std::vector<api::MediaItem>& children() const { return child_items_; }
  std::string children_heading_text() const { return children_heading_; }

 private:
  Gtk::Button back_btn_;
  Gtk::Image poster_;
  Gtk::Label title_;
  Gtk::Label meta_;
  Gtk::Label overview_;
  Gtk::Button play_btn_;
  LibraryView children_library_;
  api::MediaItem current_;
  std::vector<api::MediaItem> child_items_;
  std::string children_heading_;
  PlayCb on_play_;
  OpenCb on_child_;
  std::function<void()> on_back_;
  ImageLoader::Generation poster_gen_ = ImageLoader::make_generation();
};

}  // namespace jf
