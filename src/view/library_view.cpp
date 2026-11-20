#include "view/library_view.hpp"

#include "infra/constants.hpp"
#include "infra/logging.hpp"
#include "infra/ui_debug.hpp"

#include <gdk/gdk.h>

#include <algorithm>
#include <cmath>

namespace jf {
namespace {

constexpr const char* kLibraryCss = R"(
.library-stack {
  padding: 0;
  margin: 0;
}
.library-row {
  padding: 0;
  margin: 0;
}
.library-card {
  padding: 0;
  margin: 0;
  min-width: 0;
  min-height: 0;
  border: none;
  background: none;
  box-shadow: none;
  outline: none;
}
.library-card:hover {
  background-color: alpha(@theme_fg_color, 0.08);
}
.library-card-body {
  padding: 0;
  margin: 0;
}
)";

void apply_library_styles() {
  auto css = Gtk::CssProvider::create();
  css->load_from_data(kLibraryCss);
  if (auto screen = Gdk::Screen::get_default()) {
    Gtk::StyleContext::add_provider_for_screen(
        screen, css, GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
  }
}

Glib::RefPtr<Gdk::Pixbuf> scale_cover(const Glib::RefPtr<Gdk::Pixbuf>& src,
                                      int target_w, int target_h) {
  if (!src || target_w <= 0 || target_h <= 0) {
    return {};
  }
  const int sw = src->get_width();
  const int sh = src->get_height();
  if (sw <= 0 || sh <= 0) {
    return {};
  }
  const double scale =
      std::max(static_cast<double>(target_w) / static_cast<double>(sw),
               static_cast<double>(target_h) / static_cast<double>(sh));
  const int nw = std::max(1, static_cast<int>(std::lround(sw * scale)));
  const int nh = std::max(1, static_cast<int>(std::lround(sh * scale)));
  auto scaled = src->scale_simple(nw, nh, Gdk::INTERP_BILINEAR);
  if (!scaled) {
    return {};
  }
  const int x = std::max(0, (nw - target_w) / 2);
  const int y = std::max(0, (nh - target_h) / 2);
  const int cw = std::min(target_w, nw);
  const int ch = std::min(target_h, nh);
  auto cropped = Gdk::Pixbuf::create_subpixbuf(scaled, x, y, cw, ch);
  return cropped ? cropped->copy() : Glib::RefPtr<Gdk::Pixbuf>{};
}

/** Same dimensions as real posters; reused for missing / failed primary art. */
Glib::RefPtr<Gdk::Pixbuf> missing_image_placeholder(int w, int h) {
  static Glib::RefPtr<Gdk::Pixbuf> cached;
  static int cached_w = 0;
  static int cached_h = 0;
  if (cached && cached_w == w && cached_h == h) {
    return cached;
  }
  if (w <= 0 || h <= 0) {
    return {};
  }

  auto surface = Cairo::ImageSurface::create(Cairo::FORMAT_ARGB32, w, h);
  auto cr = Cairo::Context::create(surface);
  cr->set_source_rgb(0.20, 0.20, 0.22);
  cr->paint();
  cr->set_source_rgb(0.34, 0.34, 0.37);
  cr->set_line_width(1.0);
  cr->rectangle(0.5, 0.5, w - 1.0, h - 1.0);
  cr->stroke();

  auto layout = Pango::Layout::create(cr);
  Pango::FontDescription font;
  font.set_family("Sans");
  font.set_size(11 * PANGO_SCALE);
  layout->set_font_description(font);
  layout->set_width(std::max(1, w - 16) * PANGO_SCALE);
  layout->set_alignment(Pango::ALIGN_CENTER);
  layout->set_wrap(Pango::WRAP_WORD);
  layout->set_text("Image not found");
  int tw = 0;
  int th = 0;
  layout->get_pixel_size(tw, th);
  cr->set_source_rgb(0.72, 0.72, 0.75);
  cr->move_to(std::max(0.0, (w - tw) / 2.0), std::max(0.0, (h - th) / 2.0));
  layout->show_in_cairo_context(cr);

  cached = Glib::wrap(gdk_pixbuf_get_from_surface(surface->cobj(), 0, 0, w, h));
  cached_w = w;
  cached_h = h;
  return cached;
}

void apply_missing_placeholder(Gtk::Image& image) {
  if (auto pix = missing_image_placeholder(constants::kLibraryPosterWidth,
                                           constants::kLibraryPosterHeight)) {
    image.set(pix);
    image.queue_draw();
  }
}

}  // namespace

LibraryView::LibraryView()
    : Gtk::Box(Gtk::ORIENTATION_VERTICAL, 6) {
  set_border_width(constants::kLibraryPageBorder);
  set_hexpand(true);
  set_vexpand(true);
  apply_library_styles();
  UiDebug::tag(*this, "page.library");

  heading_.set_halign(Gtk::ALIGN_START);
  heading_.get_style_context()->add_class("title");
  heading_.set_markup("<span size=\"large\" weight=\"bold\">Library</span>");
  UiDebug::tag(heading_, "page.library.heading");
  pack_start(heading_, Gtk::PACK_SHRINK);

  status_.set_halign(Gtk::ALIGN_START);
  UiDebug::tag(status_, "page.library.status");
  pack_start(status_, Gtk::PACK_SHRINK);

  stack_.get_style_context()->add_class("library-stack");
  stack_.set_halign(Gtk::ALIGN_START);
  stack_.set_valign(Gtk::ALIGN_START);
  stack_.set_hexpand(false);
  stack_.set_vexpand(false);

  top_pad_.set_halign(Gtk::ALIGN_FILL);
  bottom_pad_.set_halign(Gtk::ALIGN_FILL);

  scroll_.set_policy(Gtk::POLICY_AUTOMATIC, Gtk::POLICY_AUTOMATIC);
  scroll_.set_propagate_natural_width(false);
  scroll_.set_propagate_natural_height(false);
  scroll_.set_overlay_scrolling(true);
  scroll_.set_hexpand(true);
  scroll_.set_vexpand(true);
  scroll_.add(stack_);

  allocate_conn_ = scroll_.signal_size_allocate().connect(
      [this](Gtk::Allocation&) {
        schedule_viewport_sync();
        if (pending_scroll_restore_) {
          // Layout/upper bounds are ready after allocate — apply saved offset.
          restore_scroll();
        }
      });

  if (auto adj = scroll_.get_vadjustment()) {
    scroll_conn_ = adj->signal_value_changed().connect([this] {
      remember_scroll();
      schedule_viewport_sync();
    });
  }

  // Gtk::Stack unmaps the library when showing detail/player; remember/restore
  // so return-from-playback lands on the same row.
  unmap_conn_ = scroll_.signal_unmap().connect([this] { remember_scroll(); });
  map_conn_ = scroll_.signal_map().connect([this] {
    if (saved_scroll_y_ > 0.5 && !items_.empty()) {
      pending_scroll_restore_ = true;
      JF_LOG_DEBUG("library", "scroll_restore_pending", "y", saved_scroll_y_);
    }
  });

  UiDebug::tag(scroll_, "page.library.scroll");
  UiDebug::tag(stack_, "page.library.grid");
  pack_start(scroll_, Gtk::PACK_EXPAND_WIDGET);
}

int LibraryView::columns_for_width(int width) const {
  if (width <= 0) {
    return 1;
  }
  const int gap = constants::kLibraryCardGap;
  const int pitch = constants::kLibraryCardPitch;
  return std::max(1, (width + gap) / (pitch + gap));
}

int LibraryView::row_stride() const {
  return constants::kLibraryCardHeight + constants::kLibraryCardGap;
}

int LibraryView::content_width(int cols) const {
  if (cols <= 0) {
    return constants::kLibraryCardPitch;
  }
  return cols * constants::kLibraryCardPitch +
         (cols - 1) * constants::kLibraryCardGap;
}

int LibraryView::total_rows(int cols) const {
  if (items_.empty() || cols <= 0) {
    return 0;
  }
  return static_cast<int>((items_.size() + static_cast<std::size_t>(cols) - 1) /
                          static_cast<std::size_t>(cols));
}

int LibraryView::content_height(int cols) const {
  const int rows = total_rows(cols);
  if (rows <= 0) {
    return 0;
  }
  return rows * constants::kLibraryCardHeight +
         (rows - 1) * constants::kLibraryCardGap;
}

void LibraryView::set_heading(const std::string& text) {
  heading_.set_markup("<span size=\"large\" weight=\"bold\">" +
                      Glib::Markup::escape_text(text) + "</span>");
}

void LibraryView::set_status(const std::string& text) {
  status_.set_text(text);
}

void LibraryView::clear_realized() {
  for (auto& [idx, card] : active_) {
    (void)idx;
    if (card && card->widget) {
      if (auto* parent =
              dynamic_cast<Gtk::Container*>(card->widget->get_parent())) {
        parent->remove(*card->widget);
      }
    }
    release_card(std::move(card));
  }
  active_.clear();
  card_ptrs_.clear();

  for (auto& row : rows_) {
    if (row.box && row.box->get_parent()) {
      stack_.remove(*row.box);
    }
  }
  rows_.clear();

  if (top_pad_.get_parent()) {
    stack_.remove(top_pad_);
  }
  if (bottom_pad_.get_parent()) {
    stack_.remove(bottom_pad_);
  }
  top_pad_.set_size_request(-1, 0);
  bottom_pad_.set_size_request(-1, 0);
}

void LibraryView::clear_items() {
  if (image_gen_) {
    image_gen_->fetch_add(1);
  }
  sync_conn_.disconnect();
  clear_realized();
  items_.clear();
  columns_ = 0;
  visible_first_row_ = 0;
  visible_last_row_ = -1;
  saved_scroll_y_ = 0.0;
  pending_scroll_restore_ = false;
}

void LibraryView::remember_scroll() {
  if (restoring_scroll_) {
    return;
  }
  if (auto adj = scroll_.get_vadjustment()) {
    saved_scroll_y_ = adj->get_value();
  }
}

void LibraryView::set_scroll_y_for_test(double y) {
  saved_scroll_y_ = std::max(0.0, y);
  // Establish full content height, then apply offset and re-sync rows.
  sync_viewport();
  restoring_scroll_ = true;
  if (auto adj = scroll_.get_vadjustment()) {
    const double max_v =
        std::max(0.0, adj->get_upper() - adj->get_page_size());
    adj->set_value(std::min(saved_scroll_y_, max_v));
    saved_scroll_y_ = adj->get_value();
  }
  restoring_scroll_ = false;
  sync_viewport();
}

void LibraryView::restore_scroll() {
  pending_scroll_restore_ = false;
  if (saved_scroll_y_ <= 0.5 || items_.empty()) {
    return;
  }
  auto adj = scroll_.get_vadjustment();
  if (!adj) {
    return;
  }
  restoring_scroll_ = true;
  // Build full scrollable height first (upper is often 0 right after remap).
  sync_viewport();
  const double max_v =
      std::max(0.0, adj->get_upper() - adj->get_page_size());
  const double y = std::min(saved_scroll_y_, max_v);
  adj->set_value(y);
  restoring_scroll_ = false;
  JF_LOG_DEBUG("library", "scroll_restored", "y", y, "max", max_v);
  // Realize cards for the restored offset.
  sync_viewport();
}

void LibraryView::release_card(std::unique_ptr<Card> card) {
  if (!card) {
    return;
  }
  if (card->bind_token) {
    card->bind_token->fetch_add(1);
  }
  card->has_art = std::make_shared<std::atomic<bool>>(false);
  if (card->image) {
    card->image->clear();
  }
  card->item_index = static_cast<std::size_t>(-1);
  card->image_url.clear();
  pool_.push_back(std::move(card));
}

std::unique_ptr<LibraryView::Card> LibraryView::acquire_card() {
  if (!pool_.empty()) {
    auto card = std::move(pool_.back());
    pool_.pop_back();
    return card;
  }
  return make_card_widget();
}

void LibraryView::schedule_viewport_sync() {
  if (items_.empty()) {
    return;
  }
  sync_conn_.disconnect();
  sync_conn_ = Glib::signal_timeout().connect(
      [this] {
        sync_viewport();
        return false;
      },
      constants::kLibraryViewportSyncMs);
}

void LibraryView::sync_viewport() {
  if (items_.empty()) {
    return;
  }

  int width = scroll_.get_allocated_width();
  if (width <= 1) {
    width = constants::kLibraryCardPitch;
  }
  const int cols = columns_for_width(width);

  const int stride = row_stride();
  const int rows = total_rows(cols);
  if (rows <= 0) {
    return;
  }

  double scroll_y = 0.0;
  double page = static_cast<double>(scroll_.get_allocated_height());
  if (auto adj = scroll_.get_vadjustment()) {
    scroll_y = adj->get_value();
    page = adj->get_page_size() > 1.0 ? adj->get_page_size() : page;
  }
  if (page < 1.0) {
    page = 600.0;
  }

  int first = static_cast<int>(scroll_y / static_cast<double>(stride)) -
              constants::kLibraryViewportOverscanRows;
  int last =
      static_cast<int>((scroll_y + page) / static_cast<double>(stride)) +
      constants::kLibraryViewportOverscanRows;
  first = std::max(0, first);
  last = std::min(rows - 1, std::max(first, last));

  // Same window → keep the stack; only ensure art is loading.
  if (cols == columns_ && first == visible_first_row_ &&
      last == visible_last_row_ && !active_.empty()) {
    for (auto& [idx, card] : active_) {
      (void)idx;
      if (card) {
        request_card_image(*card);
      }
    }
    return;
  }

  JF_LOG_DEBUG("library", "viewport_sync", "cols", cols, "first_row", first,
               "last_row", last, "items",
               static_cast<long long>(items_.size()));

  columns_ = cols;
  visible_first_row_ = first;
  visible_last_row_ = last;

  const int n_vis = last - first + 1;
  const int top_h = first * stride;
  const int visible_h =
      n_vis * constants::kLibraryCardHeight +
      std::max(0, n_vis - 1) * constants::kLibraryCardGap;
  const int bottom_h =
      std::max(0, content_height(cols) - top_h - visible_h);

  // Rebuild the lazy VStack: spacers + only visible rows.
  clear_realized();

  stack_.set_size_request(content_width(cols), -1);
  top_pad_.set_size_request(content_width(cols), top_h);
  bottom_pad_.set_size_request(content_width(cols), bottom_h);
  stack_.pack_start(top_pad_, Gtk::PACK_SHRINK, 0);

  for (int row = first; row <= last; ++row) {
    LazyRow lazy;
    lazy.row_index = row;
    lazy.box = std::make_unique<Gtk::Box>(Gtk::ORIENTATION_HORIZONTAL,
                                          constants::kLibraryCardGap);
    lazy.box->get_style_context()->add_class("library-row");
    lazy.box->set_halign(Gtk::ALIGN_START);
    lazy.box->set_valign(Gtk::ALIGN_START);
    lazy.box->set_hexpand(false);
    lazy.box->set_vexpand(false);
    if (row < last) {
      lazy.box->set_margin_bottom(constants::kLibraryCardGap);
    }

    for (int col = 0; col < cols; ++col) {
      const std::size_t idx =
          static_cast<std::size_t>(row) * static_cast<std::size_t>(cols) +
          static_cast<std::size_t>(col);
      if (idx >= items_.size()) {
        break;
      }
      auto card = acquire_card();
      bind_card(*card, idx);
      lazy.box->pack_start(*card->widget, Gtk::PACK_SHRINK, 0);
      request_card_image(*card);
      active_.emplace(idx, std::move(card));
    }

    lazy.box->show_all();
    stack_.pack_start(*lazy.box, Gtk::PACK_SHRINK, 0);
    rows_.push_back(std::move(lazy));
  }

  stack_.pack_start(bottom_pad_, Gtk::PACK_SHRINK, 0);

  card_ptrs_.clear();
  card_ptrs_.reserve(active_.size());
  std::vector<std::size_t> order;
  order.reserve(active_.size());
  for (const auto& [idx, card] : active_) {
    (void)card;
    order.push_back(idx);
  }
  std::sort(order.begin(), order.end());
  for (std::size_t idx : order) {
    card_ptrs_.push_back(active_[idx]->widget.get());
  }

  stack_.show_all();
  JF_LOG_DEBUG("library", "viewport_realized", "cols", columns_, "first_row",
               visible_first_row_, "last_row", visible_last_row_, "realized",
               static_cast<long long>(active_.size()));
  if (UiDebug::enabled()) {
    UiDebug::refresh(*this);
  }
}

void LibraryView::bind_card(Card& card, std::size_t index) {
  if (card.bind_token) {
    card.bind_token->fetch_add(1);
  }
  card.item_index = index;
  card.has_art = std::make_shared<std::atomic<bool>>(false);
  if (card.image) {
    card.image->clear();
  }

  const ItemData& data = items_[index];
  card.image_url = data.image_url;
  if (card.title) {
    card.title->set_text(data.item.name);
  }

  const std::string card_id =
      data.item.id.empty() ? ("library.card." + data.item.name)
                           : ("library.card." + data.item.id);
  if (card.widget) {
    UiDebug::tag(*card.widget, card_id);
  }
  if (card.image) {
    UiDebug::tag(*card.image, card_id + ".image");
  }
  if (card.title) {
    UiDebug::tag(*card.title, card_id + ".title");
  }
}

void LibraryView::request_card_image(Card& card) {
  if (!card.image || !card.has_art || !card.bind_token) {
    return;
  }
  if (card.has_art->load() || card.image->get_pixbuf()) {
    if (card.image->get_pixbuf()) {
      card.has_art->store(true);
    }
    return;
  }
  constexpr int kPosterW = constants::kLibraryPosterWidth;
  constexpr int kPosterH = constants::kLibraryPosterHeight;
  if (card.image_url.empty()) {
    apply_missing_placeholder(*card.image);
    card.has_art->store(true);
    return;
  }
  if (!image_gen_) {
    apply_missing_placeholder(*card.image);
    card.has_art->store(true);
    return;
  }
  const std::uint64_t gen = image_gen_->load();
  const std::uint64_t expected_bind = card.bind_token->load();
  Gtk::Image* image = card.image;
  auto has_art = card.has_art;
  auto bind_token = card.bind_token;
  ImageLoader::load_url(
      card.image_url, constants::kLibraryImageRequestWidth,
      [image, has_art, bind_token, expected_bind](
          Glib::RefPtr<Gdk::Pixbuf> pix) {
        if (!image || !has_art || !bind_token) {
          return;
        }
        if (bind_token->load() != expected_bind) {
          return;
        }
        if (has_art->load()) {
          return;
        }
        if (pix) {
          if (auto cover = scale_cover(pix, kPosterW, kPosterH)) {
            image->set(cover);
            has_art->store(true);
            image->queue_draw();
            return;
          }
        }
        apply_missing_placeholder(*image);
        has_art->store(true);
      },
      image_gen_, gen);
}

std::unique_ptr<LibraryView::Card> LibraryView::make_card_widget() {
  constexpr int kPosterW = constants::kLibraryPosterWidth;
  constexpr int kPosterH = constants::kLibraryPosterHeight;
  constexpr int kPitch = constants::kLibraryCardPitch;
  constexpr int kCardH = constants::kLibraryCardHeight;
  constexpr int kPad = constants::kLibraryCardPad;
  static_assert(kPosterH > kPosterW, "library cards must be portrait, not square");
  static_assert(kPitch == kPosterW + 2 * kPad, "card pitch must match pad+poster");

  auto card = std::make_unique<Card>();
  card->widget = std::make_unique<Gtk::Button>();
  auto* btn = card->widget.get();
  btn->set_relief(Gtk::RELIEF_NONE);
  btn->get_style_context()->add_class("library-card");
  btn->set_halign(Gtk::ALIGN_START);
  btn->set_valign(Gtk::ALIGN_START);
  btn->set_hexpand(false);
  btn->set_vexpand(false);
  btn->set_size_request(kPitch, kCardH);

  auto* box = Gtk::manage(new Gtk::Box(Gtk::ORIENTATION_VERTICAL,
                                       constants::kLibraryCardInnerGap));
  box->get_style_context()->add_class("library-card-body");
  box->set_border_width(kPad);
  box->set_size_request(kPosterW, kPosterH + constants::kLibraryCardInnerGap +
                                      constants::kLibraryTitleHeight);
  box->set_halign(Gtk::ALIGN_CENTER);
  box->set_valign(Gtk::ALIGN_START);

  auto* image = Gtk::manage(new Gtk::Image());
  image->set_size_request(kPosterW, kPosterH);
  image->set_halign(Gtk::ALIGN_CENTER);
  image->set_valign(Gtk::ALIGN_CENTER);
  card->image = image;

  auto* label = Gtk::manage(new Gtk::Label());
  label->set_line_wrap(true);
  label->set_lines(2);
  label->set_ellipsize(Pango::ELLIPSIZE_END);
  label->set_justify(Gtk::JUSTIFY_CENTER);
  label->set_halign(Gtk::ALIGN_CENTER);
  label->set_valign(Gtk::ALIGN_START);
  label->set_width_chars(14);
  label->set_max_width_chars(14);
  label->set_size_request(kPosterW, constants::kLibraryTitleHeight);
  card->title = label;

  box->pack_start(*image, Gtk::PACK_SHRINK);
  box->pack_start(*label, Gtk::PACK_SHRINK);
  btn->add(*box);

  btn->signal_clicked().connect([this, btn] {
    for (const auto& [idx, card] : active_) {
      if (card && card->widget.get() == btn) {
        if (idx < items_.size() && on_item_) {
          const auto& item = items_[idx].item;
          // Snapshot before navigation unmaps the scroll window.
          remember_scroll();
          JF_LOG_INFO("library", "card_activate", "id", item.id, "name",
                      item.name, "index", static_cast<long long>(idx),
                      "scroll_y", saved_scroll_y_);
          on_item_(item);
        }
        return;
      }
    }
  });

  btn->show_all();
  return card;
}

void LibraryView::set_items(
    const std::vector<api::MediaItem>& items,
    const std::function<std::string(const api::MediaItem&)>& image_url_for) {
  clear_items();
  JF_LOG_INFO("library", "set_items", "count",
              static_cast<long long>(items.size()));
  if (items.empty()) {
    set_status("No items");
    return;
  }
  set_status(std::to_string(items.size()) + " items");

  if (!image_gen_) {
    image_gen_ = ImageLoader::make_generation();
  }

  items_.reserve(items.size());
  for (const auto& item : items) {
    ItemData data;
    data.item = item;
    data.image_url = image_url_for ? image_url_for(item) : std::string{};
    items_.push_back(std::move(data));
  }

  sync_viewport();
}

}  // namespace jf
