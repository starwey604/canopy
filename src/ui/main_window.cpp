#include "canopy/ui/main_window.h"
#include "canopy/version.h"

#include <gtkmm/box.h>
#include <gtkmm/button.h>
#include <gtkmm/headerbar.h>
#include <gtkmm/icontheme.h>
#include <gtkmm/image.h>
#include <gtkmm/label.h>
#include <gtkmm/settings.h>
#include <gtkmm/stack.h>
#include <gtkmm/stackswitcher.h>
#include <gtkmm/stylecontext.h>
#include <gtkmm/version.h>
#include <string>

namespace canopy::ui {
namespace {

Gtk::Image& icon(const char* name, int size) {
    auto* image = Gtk::make_managed<Gtk::Image>();
    image->set_from_icon_name(std::string("canopy-") + name + "-symbolic");
    image->set_pixel_size(size);
    return *image;
}

Gtk::Box& row(const char* symbol, const char* text) {
    auto* box = Gtk::make_managed<Gtk::Box>(Gtk::Orientation::HORIZONTAL, 7);
    box->set_valign(Gtk::Align::CENTER);
    box->append(icon(symbol, 18));
    box->append(*Gtk::make_managed<Gtk::Label>(text));
    return *box;
}

Gtk::Box& empty_page(const char* symbol, const char* title, const char* detail) {
    auto* page = Gtk::make_managed<Gtk::Box>(Gtk::Orientation::VERTICAL, 6);
    page->set_valign(Gtk::Align::CENTER);
    page->set_halign(Gtk::Align::CENTER);
    auto& image = icon(symbol, 32);
    image.set_halign(Gtk::Align::CENTER);
    image.add_css_class("canopy-illustration");
    auto* heading = Gtk::make_managed<Gtk::Label>(title);
    heading->add_css_class("canopy-heading");
    auto* description = Gtk::make_managed<Gtk::Label>(detail);
    description->add_css_class("canopy-muted");
    page->append(image);
    page->append(*heading);
    page->append(*description);
    return *page;
}

Gtk::Box& bus_page() {
    auto* box = Gtk::make_managed<Gtk::Box>(Gtk::Orientation::VERTICAL);
    auto* columns = Gtk::make_managed<Gtk::Box>();
    columns->add_css_class("canopy-columns");
    columns->add_css_class("canopy-muted");
    for (auto name : {"CAN ID", "Source", "DLC", "Data (hex)", "Count", "Period (ms)"}) {
        auto* label = Gtk::make_managed<Gtk::Label>(name);
        label->set_xalign(0);
        label->set_hexpand(true);
        if (label->get_text() == "Data (hex)") label->set_width_chars(30);
        columns->append(*label);
    }
    auto& empty = empty_page("bus", "No frames captured", "No CAN adapter connected");
    empty.set_vexpand(true);
    box->append(*columns);
    box->append(empty);
    return *box;
}

} // namespace

MainWindow::MainWindow() {
    set_title("Canopy");
    set_default_size(1024, 600);

    auto theme = Gtk::IconTheme::get_for_display(get_display());
    if (!theme->has_icon("canopy-bus-symbolic"))
        theme->add_resource_path("/org/wispcan/canopy/icons");
    css_->load_from_resource("/org/wispcan/canopy/style.css");
    Gtk::StyleContext::add_provider_for_display(get_display(), css_, GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    auto settings = get_settings();
    auto changed = sigc::mem_fun(*this, &MainWindow::update_theme);
    settings->property_gtk_theme_name().signal_changed().connect(changed);
    settings->property_gtk_application_prefer_dark_theme().signal_changed().connect(changed);
#if GTKMM_CHECK_VERSION(4, 20, 0)
    settings->property_gtk_interface_color_scheme().signal_changed().connect(changed);
#endif
    update_theme();

    auto* pages = Gtk::make_managed<Gtk::Stack>();
    pages->set_vexpand(true);
    pages->add(bus_page(), "bus", "Bus");
    pages->add(empty_page("motor", "No devices detected", "Device discovery is offline"),
               "devices", "Devices");

    auto* bar = Gtk::make_managed<Gtk::HeaderBar>();
    bar->add_css_class("canopy-bar");
    bar->add_css_class("canopy-surface");
    auto& adapter = row("adapter", "Disconnected");
    adapter.add_css_class("canopy-adapter");
    bar->pack_start(adapter);
    auto* modes = Gtk::make_managed<Gtk::StackSwitcher>();
    modes->set_stack(*pages);
    modes->set_valign(Gtk::Align::CENTER);
    modes->add_css_class("canopy-modes");
    bar->set_title_widget(*modes);

    auto* stop = Gtk::make_managed<Gtk::Button>();
    stop->set_child(row("estop", "E-Stop"));
    stop->add_css_class("canopy-estop");
    stop->set_valign(Gtk::Align::CENTER);
    stop->set_sensitive(false);
    bar->pack_end(*stop);
    auto* rates = Gtk::make_managed<Gtk::Label>("RX 0   TX 0  fps");
    rates->add_css_class("canopy-mono");
    rates->add_css_class("canopy-muted");
    rates->set_margin_end(10);
    bar->pack_end(*rates);
    set_titlebar(*bar);

    auto& footer = row("diag", "Bus offline");
    footer.add_css_class("canopy-footer");
    footer.add_css_class("canopy-surface");
    footer.add_css_class("canopy-muted");
    auto* build = Gtk::make_managed<Gtk::Label>("Canopy " + std::string(version));
    build->set_hexpand(true);
    build->set_halign(Gtk::Align::END);
    footer.append(*build);

    auto* body = Gtk::make_managed<Gtk::Box>(Gtk::Orientation::VERTICAL);
    body->append(*pages);
    body->append(footer);
    set_child(*body);
}

MainWindow::~MainWindow() {
    Gtk::StyleContext::remove_provider_for_display(get_display(), css_);
}

void MainWindow::update_theme() {
    auto settings = get_settings();
    const auto name = settings->property_gtk_theme_name().get_value().lowercase();
    bool dark = settings->property_gtk_application_prefer_dark_theme().get_value() ||
                name.find("dark") != Glib::ustring::npos;
#if GTKMM_CHECK_VERSION(4, 20, 0)
    const auto scheme = settings->property_gtk_interface_color_scheme().get_value();
    if (scheme == Gtk::InterfaceColorScheme::DARK) dark = true;
    if (scheme == Gtk::InterfaceColorScheme::LIGHT) dark = false;
#endif
    remove_css_class(dark ? "canopy-light" : "canopy-dark");
    add_css_class(dark ? "canopy-dark" : "canopy-light");
}

} // namespace canopy::ui
