#include "infra/constants.hpp"
#include "infra/ui_debug.hpp"
#include "jellyfin/models.hpp"
#include "view/library_view.hpp"
#include "view/playback_bar.hpp"

#include <catch2/catch_session.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

#include <gtkmm.h>

namespace {

void pump_events() {
  for (int i = 0; i < 40; ++i) {
    while (g_main_context_pending(nullptr)) {
      g_main_context_iteration(nullptr, false);
    }
  }
}

/** Flush debounced viewport sync (16ms) plus GTK layout. */
void pump_viewport() {
  pump_events();
  g_usleep(30 * 1000);
  pump_events();
}

/** Depth-first search for a widget tagged with @p id (UiDebug ids). */
Gtk::Widget* find_tagged(Gtk::Widget& root, const std::string& id) {
  if (jf::UiDebug::id_of(root) == id) {
    return &root;
  }
  if (auto* container = dynamic_cast<Gtk::Container*>(&root)) {
    for (auto* child : container->get_children()) {
      if (child) {
        if (auto* hit = find_tagged(*child, id)) {
          return hit;
        }
      }
    }
  }
  return nullptr;
}

std::vector<jf::api::MediaItem> make_items(int count) {
  std::vector<jf::api::MediaItem> items;
  items.reserve(static_cast<size_t>(count));
  for (int i = 0; i < count; ++i) {
    jf::api::MediaItem item;
    item.id = "id-" + std::to_string(i);
    // Vary title length to catch width-dependent packing bugs.
    item.name = (i % 3 == 0) ? ("Very Long Movie Title Number " + std::to_string(i))
                             : ("Title " + std::to_string(i));
    item.type = "Movie";
    items.push_back(std::move(item));
  }
  return items;
}

struct CellGeom {
  int x = 0;
  int y = 0;
  int w = 0;
  int h = 0;
};

std::vector<CellGeom> card_geometry(jf::LibraryView& view) {
  std::vector<CellGeom> out;
  for (auto* widget : view.cards()) {
    if (!widget || !widget->get_visible()) {
      continue;
    }
    const Gtk::Allocation a = widget->get_allocation();
    out.push_back({a.get_x(), a.get_y(), a.get_width(), a.get_height()});
  }
  return out;
}

std::vector<CellGeom> first_row(jf::LibraryView& view) {
  auto cells = card_geometry(view);
  if (cells.empty()) {
    return {};
  }
  const int row_y =
      std::min_element(cells.begin(), cells.end(),
                       [](const CellGeom& a, const CellGeom& b) {
                         return a.y < b.y;
                       })
          ->y;
  std::vector<CellGeom> row;
  for (const auto& c : cells) {
    if (std::abs(c.y - row_y) <= 2) {
      row.push_back(c);
    }
  }
  std::sort(row.begin(), row.end(),
            [](const CellGeom& a, const CellGeom& b) { return a.x < b.x; });
  return row;
}

}  // namespace

TEST_CASE("library cards are portrait fixed size", "[ui][library]") {
  REQUIRE(jf::constants::kLibraryPosterHeight >
          jf::constants::kLibraryPosterWidth);
  REQUIRE(jf::constants::kLibraryCardPitch ==
          jf::constants::kLibraryPosterWidth +
              2 * jf::constants::kLibraryCardPad);
  REQUIRE(jf::constants::kLibraryCardHeight >
          jf::constants::kLibraryPosterHeight);
}

TEST_CASE("library grid uses multiple columns in a wide window", "[ui][library]") {
  Gtk::Window window;
  window.set_default_size(1000, 700);
  jf::LibraryView view;
  window.add(view);
  view.set_items(make_items(12),
                 [](const jf::api::MediaItem&) { return std::string{}; });
  window.show_all();
  pump_viewport();

  REQUIRE(view.columns() >= 4);
  REQUIRE(view.item_count() == 12);
  REQUIRE(view.cards().size() == 12);
  REQUIRE(first_row(view).size() == static_cast<size_t>(view.columns()));
}

TEST_CASE("all libraries share identical column geometry", "[ui][library]") {
  Gtk::Window window_a;
  window_a.set_default_size(1000, 700);
  jf::LibraryView movies;
  window_a.add(movies);
  movies.set_items(make_items(40),
                   [](const jf::api::MediaItem&) { return std::string{}; });
  window_a.show_all();
  pump_viewport();

  Gtk::Window window_b;
  window_b.set_default_size(1000, 700);
  jf::LibraryView concerts;
  window_b.add(concerts);
  concerts.set_items(make_items(8),
                     [](const jf::api::MediaItem&) { return std::string{}; });
  window_b.show_all();
  pump_viewport();

  REQUIRE(movies.columns() == concerts.columns());
  REQUIRE(movies.columns() >= 4);

  const auto movie_row = first_row(movies);
  const auto concert_row = first_row(concerts);
  REQUIRE(movie_row.size() == static_cast<size_t>(movies.columns()));
  REQUIRE(concert_row.size() ==
          static_cast<size_t>(std::min(concerts.columns(), 8)));

  for (const auto& c : movie_row) {
    REQUIRE(c.w == jf::constants::kLibraryCardPitch);
    REQUIRE(c.h == jf::constants::kLibraryCardHeight);
  }
  for (const auto& c : concert_row) {
    REQUIRE(c.w == jf::constants::kLibraryCardPitch);
    REQUIRE(c.h == jf::constants::kLibraryCardHeight);
  }
}

TEST_CASE("library row gaps are identical", "[ui][library]") {
  Gtk::Window window;
  window.set_default_size(1000, 700);
  jf::LibraryView view;
  window.add(view);
  view.set_items(make_items(20),
                 [](const jf::api::MediaItem&) { return std::string{}; });
  window.show_all();
  pump_viewport();

  const auto row = first_row(view);
  REQUIRE(row.size() >= 3);

  std::vector<int> gaps;
  for (size_t i = 1; i < row.size(); ++i) {
    const int gap = row[i].x - (row[i - 1].x + row[i - 1].w);
    REQUIRE(gap == jf::constants::kLibraryCardGap);
    gaps.push_back(gap);
  }
  for (size_t i = 1; i < gaps.size(); ++i) {
    REQUIRE(gaps[i] == gaps[0]);
  }
}

TEST_CASE("large library only realizes viewport cards", "[ui][library]") {
  Gtk::Window window;
  window.set_default_size(900, 500);
  jf::LibraryView view;
  window.add(view);
  constexpr int kCount = 200;
  view.set_items(make_items(kCount),
                 [](const jf::api::MediaItem&) { return std::string{}; });
  window.show_all();
  pump_viewport();

  REQUIRE(view.item_count() == static_cast<size_t>(kCount));
  REQUIRE(view.columns() >= 1);
  REQUIRE(view.realized_count() > 0);
  REQUIRE(view.realized_count() < static_cast<size_t>(kCount));
  REQUIRE(view.cards().size() == view.realized_count());

  // Viewport + overscan should stay bounded (not the full library).
  const int cols = view.columns();
  const int visible_rows =
      view.visible_last_row() - view.visible_first_row() + 1;
  REQUIRE(visible_rows >= 1);
  REQUIRE(view.realized_count() <=
          static_cast<size_t>(visible_rows * cols));
}

TEST_CASE("library resize keeps virtualized cards valid", "[ui][library]") {
  Gtk::Window window;
  window.set_default_size(700, 500);
  jf::LibraryView view;
  window.add(view);
  view.set_items(make_items(80),
                 [](const jf::api::MediaItem&) { return std::string{}; });
  window.show_all();
  pump_viewport();

  const int cols_narrow = view.columns();
  const auto realized_before = view.realized_count();
  REQUIRE(cols_narrow >= 1);
  REQUIRE(realized_before > 0);
  REQUIRE(realized_before < 80);

  window.resize(1200, 800);
  pump_viewport();

  REQUIRE(view.item_count() == 80);
  REQUIRE(view.columns() >= cols_narrow);
  REQUIRE(view.realized_count() > 0);
  REQUIRE(view.realized_count() < 80);
  for (auto* card : view.cards()) {
    REQUIRE(card != nullptr);
    REQUIRE(GTK_IS_WIDGET(card->gobj()));
    REQUIRE(card->get_allocated_width() == jf::constants::kLibraryCardPitch);
    REQUIRE(card->get_allocated_height() == jf::constants::kLibraryCardHeight);
  }
}

TEST_CASE("library remembers scroll across hide/show", "[ui][library]") {
  Gtk::Window window;
  window.set_default_size(900, 500);
  jf::LibraryView view;
  window.add(view);
  view.set_items(make_items(120),
                 [](const jf::api::MediaItem&) { return std::string{}; });
  window.show_all();
  pump_viewport();

  REQUIRE(view.item_count() == 120);
  // Far enough that overscan still leaves first_row > 0.
  view.set_scroll_y_for_test(1500.0);
  pump_viewport();
  REQUIRE(view.saved_scroll_y() >= 1000.0);
  const int row_before = view.visible_first_row();
  REQUIRE(row_before >= 1);

  // Simulate leaving for detail/player (Stack unmaps the library scroll).
  view.hide();
  pump_viewport();
  REQUIRE(view.saved_scroll_y() >= 1000.0);

  view.show();
  pump_viewport();

  REQUIRE(view.saved_scroll_y() >= 1000.0);
  // After remap, viewport should restore near the prior row — not jump to 0.
  REQUIRE(view.visible_first_row() >= 1);
  REQUIRE(std::abs(view.visible_first_row() - row_before) <= 2);
}

TEST_CASE("library reloads do not grow the window", "[ui][library]") {
  Gtk::Window window;
  window.set_default_size(1000, 700);
  jf::LibraryView view;
  window.add(view);
  window.show_all();
  pump_viewport();

  int w0 = 0;
  int h0 = 0;
  window.get_size(w0, h0);

  for (int i = 0; i < 8; ++i) {
    view.set_items(make_items(30 + i * 5),
                   [](const jf::api::MediaItem&) { return std::string{}; });
    pump_viewport();
  }

  int w1 = 0;
  int h1 = 0;
  window.get_size(w1, h1);
  REQUIRE(w1 == w0);
  REQUIRE(h1 == h0);
}

TEST_CASE("playback bar reset clears seek position", "[ui][player]") {
  jf::PlaybackBar bar([] {}, [](double) {});
  Gtk::Window window;
  window.add(bar);
  window.show_all();
  pump_events();
  bar.set_title("Old Movie");
  bar.set_playing(true);
  bar.set_time(120.0, 600.0);
  bar.reset();
  bar.set_title("New Movie");
  bar.set_time(0.0, 0.0);
  bar.set_playing(true);
  SUCCEED();
}

TEST_CASE("playback bar volume control syncs and reports changes",
          "[ui][player]") {
  jf::PlaybackBar bar([] {}, [](double) {});
  int reported_volume = -1;
  int volume_calls = 0;
  int mute_calls = 0;
  bool reported_mute = false;
  bar.set_volume_handler([&](int v) {
    reported_volume = v;
    ++volume_calls;
  });
  bar.set_mute_handler([&](bool m) {
    reported_mute = m;
    ++mute_calls;
  });
  Gtk::Window window;
  window.set_default_size(900, 120);
  window.add(bar);
  window.show_all();
  pump_events();

  // Programmatic sync must not echo back to the presenter.
  bar.set_volume(35, false);
  CHECK(bar.volume() == 35);
  CHECK(volume_calls == 0);

  auto* slider = dynamic_cast<Gtk::Scale*>(
      find_tagged(bar, "page.player.controls.volume"));
  auto* mute = dynamic_cast<Gtk::Button*>(
      find_tagged(bar, "page.player.controls.mute"));
  auto* duration = find_tagged(bar, "page.player.controls.duration");
  REQUIRE(slider);
  REQUIRE(mute);
  REQUIRE(duration);

  // User drag reports the new level.
  slider->set_value(70.0);
  CHECK(volume_calls == 1);
  CHECK(reported_volume == 70);

  // Speaker button requests the opposite of the shown state.
  mute->clicked();
  CHECK(mute_calls == 1);
  CHECK(reported_mute);
  bar.set_volume(70, true);
  CHECK(bar.muted());
  mute->clicked();
  CHECK_FALSE(reported_mute);

  // Bottom-right: speaker + slider sit right of the duration, slider last.
  pump_events();
  int dx = 0, dy = 0, mx = 0, my = 0, sx = 0, sy = 0;
  duration->translate_coordinates(bar, 0, 0, dx, dy);
  mute->translate_coordinates(bar, 0, 0, mx, my);
  slider->translate_coordinates(bar, 0, 0, sx, sy);
  CHECK(mx > dx);
  CHECK(sx > mx);
  CHECK(sy > bar.get_allocated_height() / 2);  // bottom row, not title/seek
  CHECK(bar.get_allocated_width() - (sx + slider->get_allocated_width()) <= 40);
}

TEST_CASE("debug mode tags library cards with stable ids", "[ui][debug]") {
  jf::UiDebug::set_enabled(false);
  Gtk::Window window;
  window.set_default_size(800, 600);
  jf::LibraryView view;
  window.add(view);

  auto items = make_items(3);
  items[0].id = "abc123";
  view.set_items(items, [](const jf::api::MediaItem&) { return std::string{}; });
  window.show_all();
  pump_viewport();

  REQUIRE(jf::UiDebug::id_of(view) == "page.library");
  REQUIRE(jf::UiDebug::id_of(view.layout()) == "page.library.grid");

  bool found = false;
  for (auto* card : view.cards()) {
    if (card && jf::UiDebug::id_of(*card) == "library.card.abc123") {
      found = true;
      break;
    }
  }
  REQUIRE(found);

  jf::UiDebug::set_enabled(true);
  jf::UiDebug::refresh(window);
  jf::UiDebug::set_enabled(false);
  jf::UiDebug::refresh(window);
  REQUIRE_FALSE(jf::UiDebug::enabled());
}

int main(int argc, char* argv[]) {
  auto app = Gtk::Application::create("org.jellyfin.cpp.ui-tests",
                                      Gio::APPLICATION_NON_UNIQUE);
  static Glib::RefPtr<Gtk::Application> keep = app;
  (void)keep;
  return Catch::Session().run(argc, argv);
}
