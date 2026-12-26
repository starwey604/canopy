#pragma once
#include "canopy/ui/adapter_popover.h"
#include "canopy/ui/sparkline_widget.h"
#include "canopy/ui/modal_dialog.h"
#include "canopy/ui/window_manager.h"
#include <gtkmm/applicationwindow.h>
#include <gtkmm/cssprovider.h>
#include <gtkmm/togglebutton.h>
#include <gtkmm/stack.h>
#include <gtkmm/revealer.h>
#include <glibmm/dispatcher.h>

namespace canopy::ui {
class BusView;
class DevicesView;
class DiagnosticsPanel;
class MainWindow final : public Gtk::ApplicationWindow {
public:
    explicit MainWindow(std::shared_ptr<CanopySession> session = nullptr);
    ~MainWindow() override;
    WindowManager& window_manager() noexcept { return window_manager_; }

private:
    void update_theme();
    void refresh();
    void shutdown();
    Glib::RefPtr<Gtk::CssProvider> css_ = Gtk::CssProvider::create();
    std::shared_ptr<CanopySession> session_;
    WindowManager window_manager_;
    ModalDialogHost modal_host_;
    Glib::Dispatcher dispatcher_;
    sigc::connection dispatch_, timer_;
    AdapterPopover popover_;
    Gtk::ToggleButton adapter_, health_;
    Gtk::Label summary_, wisp_{"Wisp"}, load_, rates_, state_, banner_, protocol_, counts_;
    SparklineWidget spark_;
    Gtk::Stack pages_;
    Gtk::Revealer drawer_;
    BusView* bus_;
    DevicesView* devices_;
    DiagnosticsPanel* diag_;
};
} // namespace canopy::ui
