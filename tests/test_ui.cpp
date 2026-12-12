#include "canopy/ui/main_window.h"

#include <gtkmm/application.h>
#include <gtkmm/headerbar.h>
#include <gtkmm/icontheme.h>
#include <gtkmm/settings.h>
#include <gtkmm/stackswitcher.h>
#include <gtkmm/version.h>
#include <gtk/gtk.h>
#include <iostream>
#include <stdexcept>

#define CHECK(expr) do { if (!(expr)) throw std::runtime_error(#expr); } while (false)

int main() try {
    if (!gtk_init_check()) {
        std::cout << "No display; skipping GTK smoke test\n";
        return 77;
    }
    auto app = Gtk::Application::create("org.wispcan.canopy.test", Gio::Application::Flags::NON_UNIQUE);
    CHECK(app->register_application());
    canopy::ui::MainWindow window;
    app->add_window(window);
    window.present();

    auto theme = Gtk::IconTheme::get_for_display(window.get_display());
    for (auto name : {"adapter", "bus", "motor", "diag", "disclosure", "estop"})
        CHECK(theme->has_icon(std::string("canopy-") + name + "-symbolic"));
    CHECK(g_resources_get_info("/org/wispcan/canopy/profiles/damiao_dm4310.json",
                               G_RESOURCE_LOOKUP_FLAGS_NONE, nullptr, nullptr, nullptr));
    auto css = Gtk::CssProvider::create();
    bool parsed = true;
    css->signal_parsing_error().connect([&](const auto&, const Glib::Error& error) {
        std::cerr << error.what() << '\n';
        parsed = false;
    });
    css->load_from_resource("/org/wispcan/canopy/style.css");
    CHECK(parsed);

    auto settings = window.get_settings();
#if GTKMM_CHECK_VERSION(4, 20, 0)
    settings->property_gtk_interface_color_scheme() = Gtk::InterfaceColorScheme::LIGHT;
#else
    settings->property_gtk_theme_name() = "Default";
    settings->property_gtk_application_prefer_dark_theme() = false;
#endif
    CHECK(window.has_css_class("canopy-light") && !window.has_css_class("canopy-dark"));
#if GTKMM_CHECK_VERSION(4, 20, 0)
    settings->property_gtk_interface_color_scheme() = Gtk::InterfaceColorScheme::DARK;
#else
    settings->property_gtk_application_prefer_dark_theme() = true;
#endif
    CHECK(window.has_css_class("canopy-dark") && !window.has_css_class("canopy-light"));
    auto* bar = dynamic_cast<Gtk::HeaderBar*>(window.get_titlebar());
    CHECK(bar);
    auto* modes = dynamic_cast<Gtk::StackSwitcher*>(bar->get_title_widget());
    CHECK(modes);
    auto* stack = modes->get_stack();
    CHECK(stack && stack->get_visible_child_name() == "bus");
    g_signal_emit_by_name(modes->get_last_child()->gobj(), "clicked");
    CHECK(stack->get_visible_child_name() == "devices");
    g_signal_emit_by_name(modes->get_first_child()->gobj(), "clicked");
    CHECK(stack->get_visible_child_name() == "bus");
    window.close();
    return 0;
} catch (const std::exception& error) {
    std::cerr << "GTK check failed: " << error.what() << '\n';
    return 1;
}
