#include "view/detail_view.hpp"

#include "infra/constants.hpp"
#include "infra/logging.hpp"
#include "infra/ui_debug.hpp"
#include "jellyfin/parse.hpp"

namespace jf {
namespace {

constexpr const char* kDetailCss = R"(
.detail-play {
  font-size: 1.5em;
  padding: 10px 22px;
  min-height: 0;
}
)";

void apply_detail_styles() {
  auto css = Gtk::CssProvider::create();
  css->load_from_data(kDetailCss);
  if (auto screen = Gdk::Screen::get_default()) {
    Gtk::StyleContext::add_provider_for_screen(
        screen, css, GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
  }
}

}  // namespace

DetailView::DetailView() : Gtk::Box(Gtk::ORIENTATION_VERTICAL, 8) {
  apply_detail_styles();
  set_border_width(10);
  UiDebug::tag(*this, "page.detail");

  back_btn_.set_label("← Back");
  back_btn_.set_halign(Gtk::ALIGN_START);
  back_btn_.signal_clicked().connect([this] {
    JF_LOG_INFO("detail", "back");
    if (on_back_) {
      on_back_();
    }
  });
  UiDebug::tag(back_btn_, "page.detail.back");
  pack_start(back_btn_, Gtk::PACK_SHRINK);

  auto* top = Gtk::manage(new Gtk::Box(Gtk::ORIENTATION_HORIZONTAL, 12));
  UiDebug::tag(*top, "page.detail.header");
  poster_.set_size_request(constants::kDetailPosterWidth,
                           constants::kDetailPosterHeight);
  UiDebug::tag(poster_, "page.detail.poster");
  top->pack_start(poster_, Gtk::PACK_SHRINK);

  auto* info = Gtk::manage(new Gtk::Box(Gtk::ORIENTATION_VERTICAL, 12));
  UiDebug::tag(*info, "page.detail.info");
  title_.set_halign(Gtk::ALIGN_START);
  title_.set_line_wrap(true);
  UiDebug::tag(title_, "page.detail.title");
  meta_.set_halign(Gtk::ALIGN_START);
  meta_.set_margin_top(4);
  meta_.set_margin_bottom(4);
  UiDebug::tag(meta_, "page.detail.meta");
  overview_.set_halign(Gtk::ALIGN_START);
  overview_.set_line_wrap(true);
  overview_.set_max_width_chars(80);
  UiDebug::tag(overview_, "page.detail.overview");

  auto* actions = Gtk::manage(new Gtk::Box(Gtk::ORIENTATION_HORIZONTAL, 8));
  UiDebug::tag(*actions, "page.detail.actions");
  actions->set_margin_top(10);
  actions->set_margin_bottom(10);
  play_btn_.set_label("Play");
  play_btn_.get_style_context()->add_class("detail-play");
  play_btn_.signal_clicked().connect([this] {
    JF_LOG_INFO("detail", "play_clicked", "id", current_.id, "name",
                current_.name, "type", current_.type);
    if (on_play_) {
      on_play_(current_);
    }
  });
  UiDebug::tag(play_btn_, "page.detail.play");
  actions->pack_start(play_btn_, Gtk::PACK_SHRINK);

  info->pack_start(title_, Gtk::PACK_SHRINK);
  info->pack_start(meta_, Gtk::PACK_SHRINK);
  info->pack_start(*actions, Gtk::PACK_SHRINK);
  info->pack_start(overview_, Gtk::PACK_SHRINK);
  top->pack_start(*info, Gtk::PACK_EXPAND_WIDGET);
  pack_start(*top, Gtk::PACK_SHRINK);

  children_heading_.set_halign(Gtk::ALIGN_START);
  UiDebug::tag(children_heading_, "page.detail.children.heading");
  pack_start(children_heading_, Gtk::PACK_SHRINK);

  auto* scroll = Gtk::manage(new Gtk::ScrolledWindow());
  scroll->set_policy(Gtk::POLICY_AUTOMATIC, Gtk::POLICY_AUTOMATIC);
  scroll->set_min_content_height(200);
  UiDebug::tag(*scroll, "page.detail.children.scroll");
  children_list_.set_selection_mode(Gtk::SELECTION_SINGLE);
  UiDebug::tag(children_list_, "page.detail.children");
  children_list_.signal_row_activated().connect([this](Gtk::ListBoxRow* row) {
    if (!row || !on_child_) {
      return;
    }
    const int index = row->get_index();
    if (index >= 0 && static_cast<size_t>(index) < child_items_.size()) {
      const auto& child = child_items_[static_cast<size_t>(index)];
      JF_LOG_INFO("detail", "child_activate", "id", child.id, "name",
                  child.name, "type", child.type);
      on_child_(child);
    }
  });
  scroll->add(children_list_);
  pack_start(*scroll, Gtk::PACK_EXPAND_WIDGET);
}

void DetailView::set_item(const api::MediaItem& item,
                          const std::string& image_url) {
  current_ = item;
  JF_LOG_INFO("detail", "set_item", "id", item.id, "name", item.name, "type",
              item.type);
  title_.set_markup("<span size=\"x-large\" weight=\"bold\">" +
                    Glib::Markup::escape_text(item.name) + "</span>");

  std::string meta;
  if (item.production_year > 0) {
    meta += std::to_string(item.production_year);
  }
  if (item.run_time_ticks > 0) {
    if (!meta.empty()) {
      meta += " · ";
    }
    meta += api::ticks_to_hms(item.run_time_ticks);
  }
  if (!item.type.empty()) {
    if (!meta.empty()) {
      meta += " · ";
    }
    meta += item.type;
  }
  meta_.set_text(meta);
  overview_.set_text(item.overview);

  const bool playable =
      item.type == "Movie" || item.type == "Episode" || item.type == "Video";
  play_btn_.set_sensitive(playable);

  if (!poster_gen_) {
    poster_gen_ = ImageLoader::make_generation();
  }
  const std::uint64_t gen = poster_gen_->fetch_add(1) + 1;
  poster_.clear();
  if (!image_url.empty()) {
    ImageLoader::load_url(
        image_url, constants::kDetailPosterWidth,
        [this](Glib::RefPtr<Gdk::Pixbuf> pix) {
          if (pix) {
            poster_.set(pix);
          }
        },
        poster_gen_, gen);
  }
}

void DetailView::set_children(const std::vector<api::MediaItem>& children,
                              const std::string& heading) {
  children_heading_.set_text(heading);
  child_items_ = children;
  for (auto* child : children_list_.get_children()) {
    children_list_.remove(*child);
  }
  for (const auto& item : child_items_) {
    auto* row = Gtk::manage(new Gtk::ListBoxRow());
    auto* label = Gtk::manage(new Gtk::Label());
    std::string text = item.name;
    if (item.type == "Episode" && item.index_number > 0) {
      text = "E" + std::to_string(item.index_number) + " · " + item.name;
    }
    label->set_text(text);
    label->set_halign(Gtk::ALIGN_START);
    label->set_margin_start(8);
    label->set_margin_top(6);
    label->set_margin_bottom(6);
    const std::string row_id =
        item.id.empty() ? ("page.detail.child." + item.name)
                        : ("page.detail.child." + item.id);
    UiDebug::tag(*row, row_id);
    UiDebug::tag(*label, row_id + ".label");
    row->add(*label);
    children_list_.append(*row);
  }
  children_list_.show_all();
  if (UiDebug::enabled()) {
    UiDebug::refresh(*this);
  }
}

}  // namespace jf
