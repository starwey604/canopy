#pragma once
#include <gtkmm/settings.h>
#include <array>

namespace canopy::ui {
// Platform color-scheme preference. Order: explicit GTK interface color scheme
// (portal on Linux, tests), Windows "AppsUseLightTheme", then GTK theme heuristics.
bool system_prefers_dark(const Glib::RefPtr<Gtk::Settings>&);

// Pango markup cannot read CSS variables; keep the fading byte palette here.
struct BytePalette {
    std::array<const char*, 4> background;
    const char* foreground;
};
inline const BytePalette& byte_palette(bool dark) {
    static constexpr BytePalette light{{"#8AE2D2", "#B7ECE2", "#D2F4ED", "#E2F6F2"}, "#103935"};
    static constexpr BytePalette night{{"#11675F", "#18554F", "#1C4743", "#243E3D"}, "#DEFFF8"};
    return dark ? night : light;
}
} // namespace canopy::ui
