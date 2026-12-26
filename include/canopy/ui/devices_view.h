#pragma once
#include "canopy/ui/device_ui.h"
#include <gtkmm/box.h>
#include <gtkmm/button.h>
#include <gtkmm/revealer.h>
#include <gtkmm/label.h>
#include <map>

namespace canopy::ui {
class ModalDialogHost;
class WindowManager;

class DevicesView final : public Gtk::Box {
public:
    DevicesView(CanopySession&, ModalDialogHost&, WindowManager&,
                DeviceUiRegistry registry = default_device_ui_registry());
    void update(const SessionSnapshot&);
    void prefill(const CanFrame&);
    void open_add_device_dialog();

private:
    bool open_form(std::string_view family, const CanFrame* frame = nullptr);
    CanopySession& session_;
    ModalDialogHost& modal_host_;
    WindowManager& window_manager_;
    DeviceUiRegistry registry_;
    Gtk::Revealer discovery_;
    Gtk::Label message_;
    Gtk::Button all_{"一键绑定全部"}, estop_;
    Gtk::Box quick_{Gtk::Orientation::HORIZONTAL, 8};
    Gtk::Button add_{"添加设备"};
    Gtk::Box list_{Gtk::Orientation::VERTICAL, 10};
    Gtk::Label empty_{"尚未绑定设备 · 可手动添加或等待设备反馈帧"};
    std::map<uint64_t, DeviceCardBase*> cards_;
    std::vector<DiscoveryCandidate> unbound_;
};
} // namespace canopy::ui
