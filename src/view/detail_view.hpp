#pragma once

#include "infra/image_loader.hpp"
#include "jellyfin/models.hpp"

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include <gtkmm.h>

namespace jf {

class DetailView : public Gtk::Box {
 public:
  using PlayCb = std::function<void(const api::MediaItem&)>;
  using OpenCb = std::function<void(const api::MediaItem&)>;

  DetailView();

  void set_item(const api::MediaItem& item, const std::string& image_url);
  void set_children(const std::vector<api::MediaItem>& children,
                    const std::string& heading);
  void set_play_handler(PlayCb cb) { on_play_ = std::move(cb); }
  void set_child_handler(OpenCb cb) { on_child_ = std::move(cb); }
  void set_back_handler(std::function<void()> cb) { on_back_ = std::move(cb); }

  const api::MediaItem& current_item() const { return current_; }
  const std::vector<api::MediaItem>& children() const { return child_items_; }
  std::string children_heading_text() const {
    return children_heading_.get_text();
  }

 private:
  Gtk::Button back_btn_;
  Gtk::Image poster_;
  Gtk::Label title_;
  Gtk::Label meta_;
  Gtk::Label overview_;
  Gtk::Button play_btn_;
  Gtk::Label children_heading_;
  Gtk::ListBox children_list_;
  api::MediaItem current_;
  std::vector<api::MediaItem> child_items_;
  PlayCb on_play_;
  OpenCb on_child_;
  std::function<void()> on_back_;
  ImageLoader::Generation poster_gen_ = ImageLoader::make_generation();
};

}  // namespace jf
