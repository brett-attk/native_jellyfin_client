#include "infra/ui_debug.hpp"

#include <cstring>
#include <functional>
#include <string>

namespace jf {
namespace {

constexpr const char* kIdKey = "jf-ui-debug-id";
constexpr const char* kHookKey = "jf-ui-debug-hook";
constexpr const char* kPrevTipKey = "jf-ui-debug-prev-tip";

bool g_enabled = false;

std::string* id_ptr(const Gtk::Widget& widget) {
  return static_cast<std::string*>(
      g_object_get_data(G_OBJECT(widget.gobj()), kIdKey));
}

void ensure_draw_hook(Gtk::Widget& widget);

bool is_interesting(Gtk::Widget& widget) {
  // Prefer interactive / labeled surfaces; skip anonymous layout chrome.
  if (dynamic_cast<Gtk::Button*>(&widget) ||
      dynamic_cast<Gtk::Entry*>(&widget) ||
      dynamic_cast<Gtk::Label*>(&widget) ||
      dynamic_cast<Gtk::Image*>(&widget) ||
      dynamic_cast<Gtk::Scale*>(&widget) ||
      dynamic_cast<Gtk::EventBox*>(&widget) ||
      dynamic_cast<Gtk::FlowBox*>(&widget) ||
      dynamic_cast<Gtk::ListBox*>(&widget) ||
      dynamic_cast<Gtk::ListBoxRow*>(&widget) ||
      dynamic_cast<Gtk::ScrolledWindow*>(&widget) ||
      dynamic_cast<Gtk::Stack*>(&widget) ||
      dynamic_cast<Gtk::MenuItem*>(&widget) ||
      dynamic_cast<Gtk::MenuBar*>(&widget) ||
      dynamic_cast<Gtk::SearchEntry*>(&widget)) {
    return true;
  }
  return id_ptr(widget) != nullptr;
}

std::string type_token(Gtk::Widget& widget) {
  const GType type = G_OBJECT_TYPE(widget.gobj());
  const char* name = g_type_name(type);
  if (!name) {
    return "Widget";
  }
  if (std::strncmp(name, "Gtk", 3) == 0) {
    return name + 3;
  }
  return name;
}

bool on_draw(Gtk::Widget* widget, const Cairo::RefPtr<Cairo::Context>& cr) {
  if (!g_enabled || !widget) {
    return false;
  }
  const std::string* id = id_ptr(*widget);
  if (!id || id->empty()) {
    return false;
  }

  const int w = widget->get_allocated_width();
  const int h = widget->get_allocated_height();
  if (w < 8 || h < 8) {
    return false;
  }

  cr->save();
  cr->set_source_rgba(0.95, 0.15, 0.2, 0.75);
  cr->set_line_width(1.0);
  cr->rectangle(0.5, 0.5, w - 1.0, h - 1.0);
  cr->stroke();

  auto layout = widget->create_pango_layout(*id);
  Pango::FontDescription font;
  font.set_family("Sans");
  font.set_size(8 * PANGO_SCALE);
  layout->set_font_description(font);
  int tw = 0;
  int th = 0;
  layout->get_pixel_size(tw, th);
  const int pad_x = 3;
  const int pad_y = 1;
  const int bw = tw + pad_x * 2;
  const int bh = th + pad_y * 2;

  cr->set_source_rgba(0.75, 0.05, 0.1, 0.88);
  cr->rectangle(0, 0, bw, bh);
  cr->fill();

  cr->set_source_rgb(1.0, 1.0, 1.0);
  cr->move_to(pad_x, pad_y);
  layout->show_in_cairo_context(cr);
  cr->restore();
  return false;
}

void ensure_draw_hook(Gtk::Widget& widget) {
  if (g_object_get_data(G_OBJECT(widget.gobj()), kHookKey)) {
    return;
  }
  g_object_set_data(G_OBJECT(widget.gobj()), kHookKey, GINT_TO_POINTER(1));
  widget.signal_draw().connect(
      [&widget](const Cairo::RefPtr<Cairo::Context>& cr) {
        return on_draw(&widget, cr);
      },
      true);  // after the widget's own draw
}

void walk(Gtk::Widget& widget, const std::string& path, int sibling_index) {
  ensure_draw_hook(widget);

  if (!id_ptr(widget) && is_interesting(widget)) {
    const std::string auto_id =
        path.empty()
            ? ("auto." + type_token(widget) + "." + std::to_string(sibling_index))
            : (path + "." + type_token(widget) + "." +
               std::to_string(sibling_index));
    UiDebug::tag(widget, auto_id);
  }

  if (auto* box = dynamic_cast<Gtk::Container*>(&widget)) {
    const std::string child_base =
        id_ptr(widget) ? *id_ptr(widget)
                       : (path.empty() ? type_token(widget)
                                       : path + "." + type_token(widget));
    int i = 0;
    for (auto* child : box->get_children()) {
      if (!child) {
        continue;
      }
      walk(*child, child_base, i++);
    }
  }

  widget.queue_draw();
}

}  // namespace

void UiDebug::tag(Gtk::Widget& widget, const std::string& id) {
  auto* stored = new std::string(id);
  g_object_set_data_full(
      G_OBJECT(widget.gobj()), kIdKey, stored,
      [](gpointer data) { delete static_cast<std::string*>(data); });
  widget.set_name(id);
  ensure_draw_hook(widget);
  if (g_enabled) {
    widget.set_tooltip_text(id);
    widget.queue_draw();
  }
}

std::string UiDebug::id_of(const Gtk::Widget& widget) {
  if (const std::string* id = id_ptr(widget)) {
    return *id;
  }
  return {};
}

void UiDebug::set_enabled(bool enabled) { g_enabled = enabled; }

bool UiDebug::enabled() { return g_enabled; }

void UiDebug::refresh(Gtk::Widget& root) {
  walk(root, "root", 0);
  std::function<void(Gtk::Widget&)> apply_tips = [&](Gtk::Widget& w) {
    const std::string id = id_of(w);
    if (!id.empty()) {
      if (g_enabled) {
        if (!g_object_get_data(G_OBJECT(w.gobj()), kPrevTipKey)) {
          const Glib::ustring cur = w.get_tooltip_text();
          if (!cur.empty() && cur != id) {
            g_object_set_data_full(
                G_OBJECT(w.gobj()), kPrevTipKey, new std::string(cur),
                [](gpointer data) { delete static_cast<std::string*>(data); });
          }
        }
        w.set_tooltip_text(id);
      } else {
        if (auto* prev = static_cast<std::string*>(
                g_object_get_data(G_OBJECT(w.gobj()), kPrevTipKey))) {
          w.set_tooltip_text(*prev);
          g_object_set_data(G_OBJECT(w.gobj()), kPrevTipKey, nullptr);
        } else if (w.get_tooltip_text() == id) {
          w.set_has_tooltip(false);
        }
      }
    }
    if (auto* c = dynamic_cast<Gtk::Container*>(&w)) {
      for (auto* child : c->get_children()) {
        if (child) {
          apply_tips(*child);
        }
      }
    }
    w.queue_draw();
  };
  apply_tips(root);
}

}  // namespace jf
