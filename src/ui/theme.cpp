#include "theme.h"
#include <gtkmm/version.h>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

namespace canopy::ui {
namespace {
#ifdef _WIN32
// Returns 1 for dark, 0 for light, -1 when the value is unavailable (pre-1809 Windows).
int windows_apps_dark() {
    DWORD value = 1, size = sizeof(value);
    auto rc = RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                           L"AppsUseLightTheme", RRF_RT_REG_DWORD, nullptr, &value, &size);
    return rc == ERROR_SUCCESS ? value == 0 : -1;
}
#endif
} // namespace

bool system_prefers_dark(const Glib::RefPtr<Gtk::Settings>& settings) {
#if GTKMM_CHECK_VERSION(4, 20, 0)
    const auto scheme = settings->property_gtk_interface_color_scheme().get_value();
    if (scheme == Gtk::InterfaceColorScheme::DARK)
        return true;
    if (scheme == Gtk::InterfaceColorScheme::LIGHT)
        return false;
#endif
#ifdef _WIN32
    if (auto dark = windows_apps_dark(); dark >= 0)
        return dark;
#endif
    const auto name = settings->property_gtk_theme_name().get_value().lowercase();
    return settings->property_gtk_application_prefer_dark_theme().get_value() ||
           name.find("dark") != Glib::ustring::npos;
}
} // namespace canopy::ui
