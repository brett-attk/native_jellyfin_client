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

  // Same card grid as page.library (embedded — no extra page chrome).
  children_library_.set_border_width(0);
  children_library_.set_hexpand(true);
  children_library_.set_vexpand(true);
  UiDebug::tag(children_library_, "page.detail.children");
  children_library_.set_item_activated([this](const api::MediaItem& item) {
    JF_LOG_INFO("detail", "child_activate", "id", item.id, "name", item.name,
                "type", item.type);
    if (on_child_) {
      on_child_(item);
    }
  });
  pack_start(children_library_, Gtk::PACK_EXPAND_WIDGET);
  children_library_.hide();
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
                              const std::string& heading,
                              const ImageUrlFn& image_url_for) {
  child_items_ = children;
  children_heading_ = heading;

  if (children.empty() && heading.empty()) {
    children_library_.hide();
    children_library_.set_items({}, {});
    return;
  }

  children_library_.show();
  if (heading == "Loading…") {
    children_library_.set_heading("");
    children_library_.set_items({}, {});
    children_library_.set_status("Loading…");
    return;
  }

  children_library_.set_heading(heading);
  children_library_.set_items(children, image_url_for);
  if (UiDebug::enabled()) {
    UiDebug::refresh(*this);
  }
}

}  // namespace jf
