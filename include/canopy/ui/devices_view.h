#pragma once
#include "canopy/session.h"
#include <gtkmm/box.h>
#include <gtkmm/flowbox.h>
#include <gtkmm/popover.h>
#include <gtkmm/entry.h>
#include <gtkmm/togglebutton.h>
#include <gtkmm/revealer.h>
#include <gtkmm/label.h>
#include <map>

namespace canopy::ui {
class MotorCard;
class DevicesView final : public Gtk::Box {
public:
    explicit DevicesView(CanopySession&);
    ~DevicesView() override;
    void update(const SessionSnapshot&);
    void prefill(const CanFrame&);

private:
    void bind(uint32_t tx, uint32_t rx);
    CanopySession& session_;
    Gtk::Revealer discovery_;
    Gtk::Label message_;
    Gtk::Button all_{"一键绑定全部"}, disable_{"全部失能"};
    Gtk::Box quick_{Gtk::Orientation::HORIZONTAL, 8};
    Gtk::ToggleButton add_{"添加设备"};
    Gtk::Popover binding_;
    Gtk::Entry name_, tx_, rx_;
    Gtk::Label error_, empty_{"尚未绑定设备 · 可手动添加或等待达妙反馈帧"};
    Gtk::FlowBox flow_;
    std::map<uint64_t, MotorCard*> cards_;
    std::vector<std::pair<uint32_t, uint32_t>> unbound_;
};
} // namespace canopy::ui
