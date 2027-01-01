#include "canopy/ui/main_window.h"
#include <glibmm/miscutils.h>

#include <gtkmm/application.h>

#ifdef __APPLE__
#include <filesystem>
#include <mach-o/dyld.h>
#include <vector>

namespace {
void configure_macos_bundle_paths() {
    uint32_t size = 0;
    _NSGetExecutablePath(nullptr, &size);
    if (size == 0)
        return;
    std::vector<char> buf(size);
    if (_NSGetExecutablePath(buf.data(), &size) != 0)
        return;
    std::error_code ec;
    auto exe = std::filesystem::weakly_canonical(buf.data(), ec);
    if (ec)
        return;
    auto resources = exe.parent_path().parent_path() / "Resources";
    auto schemas = resources / "share" / "glib-2.0" / "schemas";
    if (Glib::getenv("GSETTINGS_SCHEMA_DIR").empty() && std::filesystem::exists(schemas / "gschemas.compiled", ec))
        Glib::setenv("GSETTINGS_SCHEMA_DIR", schemas.string(), true);
    auto share = resources / "share";
    if (std::filesystem::is_directory(share, ec)) {
        auto current = Glib::getenv("XDG_DATA_DIRS");
        auto value = current.empty() ? share.string() + ":/usr/local/share:/usr/share"
                                     : share.string() + ":" + current;
        Glib::setenv("XDG_DATA_DIRS", value, true);
    }
    auto loaders = resources / "lib" / "gdk-pixbuf-2.0" / "loaders.cache";
    if (Glib::getenv("GDK_PIXBUF_MODULE_FILE").empty() && std::filesystem::exists(loaders, ec))
        Glib::setenv("GDK_PIXBUF_MODULE_FILE", loaders.string(), true);
    auto gio_modules = resources / "lib" / "gio" / "modules";
    if (Glib::getenv("GIO_MODULE_DIR").empty() && std::filesystem::is_directory(gio_modules, ec))
        Glib::setenv("GIO_MODULE_DIR", gio_modules.string(), true);
}
} // namespace
#endif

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
#ifdef __APPLE__
    configure_macos_bundle_paths();
#endif
#ifdef _WIN32
    configure_win32_renderer();
#endif
    Glib::set_application_name("Canopy");
    auto app = Gtk::Application::create("org.wispcan.canopy");
    return app->make_window_and_run<canopy::ui::MainWindow>(argc, argv);
}
