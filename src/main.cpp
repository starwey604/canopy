#include "canopy/ui/main_window.h"
#include <glibmm/miscutils.h>

#include <gtkmm/application.h>

#ifdef _WIN32
#include <windows.h>

namespace {
bool has_angle_runtime() {
    wchar_t found[MAX_PATH];
    return SearchPathW(nullptr, L"libEGL.dll", nullptr, MAX_PATH, found, nullptr) != 0 &&
           SearchPathW(nullptr, L"libGLESv2.dll", nullptr, MAX_PATH, found, nullptr) != 0;
}

void configure_win32_renderer() {
    // Respect explicit user renderer/GDK overrides.
    if (!Glib::getenv("GSK_RENDERER").empty())
        return;
    if (has_angle_runtime()) {
        // Prefer ANGLE (EGL -> Direct3D 11 + DirectComposition) for hardware-accelerated
        // rendering with proper per-pixel alpha, and disable WGL which produces opaque
        // black margins around popovers and CSD shadows on many Windows GPU drivers.
        // If ANGLE initialization fails (e.g. headless/RDP), GTK falls back to Cairo.
        if (Glib::getenv("GDK_DISABLE").empty())
            Glib::setenv("GDK_DISABLE", "wgl", true);
        return;
    }
    // Without ANGLE, avoid WGL and fall back to Cairo so popovers/CSD render cleanly.
    Glib::setenv("GSK_RENDERER", "cairo", true);
}
} // namespace
#endif

int main(int argc, char** argv) {
#ifdef _WIN32
    configure_win32_renderer();
#endif
    Glib::set_application_name("Canopy");
    auto app = Gtk::Application::create("org.wispcan.canopy");
    return app->make_window_and_run<canopy::ui::MainWindow>(argc, argv);
}
