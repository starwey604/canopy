#pragma once
#include "canopy/ui/device_ui.h"
#include <gtkmm/box.h>
#include <gtkmm/flowbox.h>
#include <gtkmm/popover.h>
#include <gtkmm/entry.h>
#include <gtkmm/togglebutton.h>
#include <gtkmm/revealer.h>
#include <gtkmm/label.h>
#include <map>
#include <gtkmm/stack.h>

namespace canopy::ui {

class DevicesView final : public Gtk::Box {
public:
    explicit DevicesView(CanopySession&, DeviceUiRegistry registry = default_device_ui_registry());
    ~DevicesView() override;
    void update(const SessionSnapshot&);
    void prefill(const CanFrame&);

private:
    CanopySession& session_;
    DeviceUiRegistry registry_;
    Gtk::Revealer discovery_;
    Gtk::Label message_;
    Gtk::Button all_{"一键绑定全部"}, estop_;
    Gtk::Box quick_{Gtk::Orientation::HORIZONTAL, 8};
    Gtk::ToggleButton add_{"添加设备"};
    Gtk::Popover binding_;
    Gtk::Stack stack_;
    std::vector<DeviceBindForm*> forms_;
    Gtk::Label empty_{"尚未绑定设备 · 可手动添加或等待设备反馈帧"};
    Gtk::FlowBox flow_;
    std::map<uint64_t, DeviceCardBase*> cards_;
    std::vector<DiscoveryCandidate> unbound_;
};
} // namespace canopy::ui
