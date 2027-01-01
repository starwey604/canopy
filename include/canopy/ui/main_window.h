#pragma once
#include "canopy/ui/adapter_popover.h"
#include "canopy/ui/app_settings.h"
#include "canopy/ui/sparkline_widget.h"
#include "canopy/ui/modal_dialog.h"
#include "canopy/ui/window_manager.h"
#include <gdkmm/display.h>
#include <gtkmm/applicationwindow.h>
#include <gtkmm/cssprovider.h>
#include <gtkmm/menubutton.h>
#include <gtkmm/togglebutton.h>
#include <gtkmm/stack.h>
#include <gtkmm/stackswitcher.h>
#include <glibmm/dispatcher.h>
#include <giomm/simpleaction.h>

namespace canopy::ui {
class BusView;
class DevicesView;
class AdapterView;
class MainWindow final : public Gtk::ApplicationWindow {
public:
    explicit MainWindow(std::shared_ptr<CanopySession> session = nullptr);
    ~MainWindow() override;
    WindowManager& window_manager() noexcept { return window_manager_; }
    AppSettings& settings() noexcept { return settings_; }
    void show_page(const char* name);
    void set_theme_preference(ThemePreference);

private:
    void build_header();
    void install_actions();
    void install_shortcuts();
    void show_about();
    void show_shortcuts();
    void open_connect();
    void rescan();
    void update_theme();
    void refresh();
    void shutdown();
    AppSettings settings_;
    Glib::RefPtr<Gdk::Display> css_display_;
    Glib::RefPtr<Gtk::CssProvider> theme_css_ = Gtk::CssProvider::create();
    Glib::RefPtr<Gtk::CssProvider> css_ = Gtk::CssProvider::create();
    std::shared_ptr<CanopySession> session_;
    WindowManager window_manager_;
    ModalDialogHost modal_host_;
    Glib::Dispatcher dispatcher_;
    sigc::connection dispatch_, timer_, scan_timer_, theme_poll_;
    AdapterPopover popover_;
    Gtk::ToggleButton adapter_;
    Gtk::MenuButton menu_;
    Gtk::Button estop_, health_;
    Gtk::Label status_dot_{"\u25cf"}, summary_, stats_, health_dot_{"\u25cf"}, health_text_, banner_, protocol_,
        counts_;
    Gtk::Box stats_box_{Gtk::Orientation::HORIZONTAL, 8};
    SparklineWidget spark_;
    Gtk::Stack pages_;
    Gtk::StackSwitcher modes_;
    Glib::RefPtr<Gio::SimpleAction> theme_action_;
    BusView* bus_{};
    DevicesView* devices_{};
    AdapterView* adapter_view_{};
    bool dark_{}, was_connected_{};
};
} // namespace canopy::ui
