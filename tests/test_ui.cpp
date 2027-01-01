#include "canopy/ui/main_window.h"
#include "canopy/ui/devices_view.h"
#include "gtk_test_helpers.h"

#include <gtkmm/application.h>
#include <gtkmm/headerbar.h>
#include <gtkmm/icontheme.h>
#include <gtkmm/settings.h>
#include <gtkmm/stackswitcher.h>
#include <gtkmm/version.h>
#include <gtk/gtk.h>
#include <iostream>
#include <stdexcept>

int main() try {
    if (!gtk_init_check()) {
        std::cout << "No display; skipping GTK smoke test\n";
        return 77;
    }
    gtk_test::isolate_settings();
    auto app = Gtk::Application::create("org.wispcan.canopy.test", Gio::Application::Flags::NON_UNIQUE);
    CHECK(app->register_application());
    canopy::ui::MainWindow window;
    app->add_window(window);
    window.present();

    auto theme = Gtk::IconTheme::get_for_display(window.get_display());
    CHECK(theme->has_icon("org.wispcan.canopy"));
    for (auto name : {"adapter", "bus", "motor", "diag", "disclosure", "estop", "menu", "pause", "play", "trash",
                      "sidebar", "edit", "add", "star", "close", "refresh", "info", "copy", "history"})
        CHECK(theme->has_icon(std::string("canopy-") + name + "-symbolic"));
    CHECK(g_resources_get_info("/org/wispcan/canopy/profiles/damiao_dm4310.json",
                               G_RESOURCE_LOOKUP_FLAGS_NONE, nullptr, nullptr, nullptr));
    for (auto res : {"/org/wispcan/canopy/theme-light.css", "/org/wispcan/canopy/theme-dark.css",
                     "/org/wispcan/canopy/style.css"}) {
        auto css = Gtk::CssProvider::create();
        bool parsed = true;
        css->signal_parsing_error().connect([&](const auto&, const Glib::Error& error) {
            std::cerr << res << ": " << error.what() << '\n';
            parsed = false;
        });
        css->load_from_resource(res);
        CHECK(parsed);
    }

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
    auto estop = [](Gtk::Button& b) { return b.has_css_class("canopy-estop"); };
    // The header E-Stop exists but stays hidden until a motor is enabled.
    auto& header_estop = gtk_test::widget<Gtk::Button>(*bar, "header-estop");
    CHECK(estop(header_estop) && !header_estop.get_visible());
    auto& devices = gtk_test::widget<canopy::ui::DevicesView>(window);
    CHECK(gtk_test::find<Gtk::Button>(devices, estop));
    auto* modes = dynamic_cast<Gtk::StackSwitcher*>(bar->get_title_widget());
    CHECK(modes);
    auto* stack = modes->get_stack();
    CHECK(stack && stack->get_visible_child_name() == "bus");
    g_signal_emit_by_name(modes->get_first_child()->get_next_sibling()->gobj(), "clicked");
    CHECK(stack->get_visible_child_name() == "devices");
    g_signal_emit_by_name(modes->get_last_child()->gobj(), "clicked");
    CHECK(stack->get_visible_child_name() == "adapter");
    g_signal_emit_by_name(modes->get_first_child()->gobj(), "clicked");
    CHECK(stack->get_visible_child_name() == "bus");
    window.close();
    return 0;
} catch (const std::exception& error) {
    std::cerr << "GTK check failed: " << error.what() << '\n';
    return 1;
}
