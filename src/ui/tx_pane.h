#pragma once
#include "canopy/session.h"
#include <gtkmm/box.h>
#include <gtkmm/paned.h>
#include <gtkmm/togglebutton.h>
#include <gtkmm/stack.h>
#include <gtkmm/dropdown.h>
#include <gtkmm/spinbutton.h>
#include <gtkmm/label.h>

namespace canopy::ui {
class FrameEditor;
class SlotRow;
class TxPane final : public Gtk::Box {
public:
    TxPane(CanopySession&, Gtk::Paned&);
    void set_compact(bool);
    void update(const SessionSnapshot&);
    void compose(const CanFrame&, bool periodic);

private:
    void layout();
    CanopySession& session_;
    Gtk::Paned& split_;
    Gtk::ToggleButton open_;
    Gtk::Stack tabs_;
    Gtk::Box editor_{Gtk::Orientation::HORIZONTAL, 7};
    Gtk::Label mode_, hint_;
    Gtk::DropDown slot_;
    Gtk::SpinButton period_;
    Gtk::Button stop_{"全部停止"};
    FrameEditor *single_, *periodic_;
    std::array<SlotRow*, 8> rows_;
};
} // namespace canopy::ui
