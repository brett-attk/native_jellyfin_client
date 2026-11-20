#include "infra/theme.hpp"

#include "infra/logging.hpp"

#include <cstdlib>
#include <optional>
#include <string>

#include <gio/gio.h>
#include <giomm.h>
#include <gtkmm.h>

namespace jf {
namespace {

constexpr const char* kGnomeInterfaceSchema = "org.gnome.desktop.interface";
constexpr const char* kColorSchemeKey = "color-scheme";
constexpr const char* kGtkThemeKey = "gtk-theme";

Glib::RefPtr<Gio::Settings> g_watched_settings;

bool name_looks_dark(std::string name) {
  for (char& c : name) {
    if (c >= 'A' && c <= 'Z') {
      c = static_cast<char>(c - 'A' + 'a');
    }
  }
  return name.find("dark") != std::string::npos ||
         name.find("noir") != std::string::npos;
}

Glib::RefPtr<Gio::SettingsSchema> gnome_interface_schema() {
  auto source = Gio::SettingsSchemaSource::get_default();
  if (!source) {
    return {};
  }
  return source->lookup(kGnomeInterfaceSchema, true);
}

Glib::RefPtr<Gio::Settings> gnome_interface_settings() {
  auto schema = gnome_interface_schema();
  if (!schema) {
    return {};
  }
  return Gio::Settings::create(kGnomeInterfaceSchema);
}

std::optional<bool> gnome_color_scheme_pref(
    const Glib::RefPtr<Gio::Settings>& settings,
    const Glib::RefPtr<Gio::SettingsSchema>& schema) {
  if (!settings || !schema || !schema->has_key(kColorSchemeKey)) {
    return std::nullopt;
  }
  const auto scheme = settings->get_string(kColorSchemeKey);
  if (scheme == "prefer-dark") {
    return true;
  }
  if (scheme == "prefer-light") {
    return false;
  }
  // "default" → fall through to theme / portal.
  return std::nullopt;
}

std::optional<bool> gtk_theme_pref(
    const Glib::RefPtr<Gio::Settings>& settings,
    const Glib::RefPtr<Gio::SettingsSchema>& schema) {
  if (settings && schema && schema->has_key(kGtkThemeKey)) {
    const auto theme = settings->get_string(kGtkThemeKey);
    if (!theme.empty()) {
      return name_looks_dark(theme);
    }
  }
  if (const char* env = std::getenv("GTK_THEME")) {
    if (env[0] != '\0') {
      return name_looks_dark(env);
    }
  }
  return std::nullopt;
}

/** xdg-desktop-portal: 0=no pref, 1=prefer dark, 2=prefer light */
std::optional<bool> portal_appearance_pref() {
  GError* error = nullptr;
  GDBusProxy* proxy = g_dbus_proxy_new_for_bus_sync(
      G_BUS_TYPE_SESSION, G_DBUS_PROXY_FLAGS_NONE, nullptr,
      "org.freedesktop.portal.Desktop", "/org/freedesktop/portal/desktop",
      "org.freedesktop.portal.Settings", nullptr, &error);
  if (!proxy) {
    if (error) {
      g_error_free(error);
    }
    return std::nullopt;
  }

  GVariant* reply = g_dbus_proxy_call_sync(
      proxy, "Read",
      g_variant_new("(ss)", "org.freedesktop.appearance", "color-scheme"),
      G_DBUS_CALL_FLAGS_NONE, 500, nullptr, &error);
  g_object_unref(proxy);
  if (!reply) {
    if (error) {
      g_error_free(error);
    }
    return std::nullopt;
  }

  // Reply: (v) where v is a uint32 (or nested variant of uint32).
  GVariant* inner = nullptr;
  g_variant_get(reply, "(v)", &inner);
  g_variant_unref(reply);
  if (!inner) {
    return std::nullopt;
  }

  guint32 value = 0;
  if (g_variant_is_of_type(inner, G_VARIANT_TYPE_UINT32)) {
    value = g_variant_get_uint32(inner);
  } else if (g_variant_is_of_type(inner, G_VARIANT_TYPE_VARIANT)) {
    GVariant* nested = g_variant_get_variant(inner);
    if (nested && g_variant_is_of_type(nested, G_VARIANT_TYPE_UINT32)) {
      value = g_variant_get_uint32(nested);
    }
    if (nested) {
      g_variant_unref(nested);
    }
  }
  g_variant_unref(inner);

  if (value == 1) {
    return true;
  }
  if (value == 2) {
    return false;
  }
  return std::nullopt;
}

struct DarkPref {
  bool dark = false;
  const char* source = "unset";
};

DarkPref resolve_dark_preference() {
  // Prefer explicit user appearance settings, then theme name heuristics.
  if (auto portal = portal_appearance_pref()) {
    return {*portal, "xdg-desktop-portal"};
  }

  auto schema = gnome_interface_schema();
  auto settings = gnome_interface_settings();
  if (auto scheme = gnome_color_scheme_pref(settings, schema)) {
    return {*scheme, "gnome-color-scheme"};
  }
  if (auto theme = gtk_theme_pref(settings, schema)) {
    return {*theme, "gtk-theme"};
  }
  return {false, "light-fallback"};
}

void apply_color_scheme() {
  auto gtk_settings = Gtk::Settings::get_default();
  if (!gtk_settings) {
    return;
  }
  const auto pref = resolve_dark_preference();
  gtk_settings->property_gtk_application_prefer_dark_theme() = pref.dark;
  JF_LOG_INFO("ui", "theme_applied", "dark", pref.dark, "source", pref.source);
}

}  // namespace

void init_color_scheme() {
  apply_color_scheme();

  auto settings = gnome_interface_settings();
  if (!settings) {
    return;
  }
  g_watched_settings = settings;
  g_watched_settings->signal_changed().connect([](const Glib::ustring& key) {
    if (key == kColorSchemeKey || key == kGtkThemeKey) {
      apply_color_scheme();
    }
  });
}

void refresh_color_scheme() { apply_color_scheme(); }

}  // namespace jf
