#pragma once
#include "canopy/session.h"
#include <gtkmm/popover.h>
#include <gtkmm/dropdown.h>
#include <gtkmm/checkbutton.h>
#include <gtkmm/switch.h>
#include <gtkmm/label.h>
#include <gtkmm/button.h>

namespace canopy::ui {
class AdapterPopover final : public Gtk::Popover {
public:
    explicit AdapterPopover(CanopySession&);
    void update(const SessionSnapshot&);
    void open();

private:
    void enumerate();
    CanopySession& session_;
    std::vector<AdapterDescriptor> list_;
    Gtk::DropDown adapter_, nominal_, data_, nominal_sp_, data_sp_;
    Gtk::Switch fd_;
    Gtk::CheckButton listen_{"只听 (Listen-Only)"}, loop_{"回环 (Loopback)"};
    Gtk::Label actual_;
    Gtk::Button connect_{"连接"}, refresh_{"刷新"};
};
} // namespace canopy::ui
