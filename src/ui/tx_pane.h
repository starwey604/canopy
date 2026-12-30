#pragma once
#include "canopy/session.h"
#include "canopy/ui/app_settings.h"
#include <gtkmm/box.h>
#include <gtkmm/button.h>
#include <gtkmm/entry.h>
#include <gtkmm/label.h>
#include <gtkmm/menubutton.h>
#include <gtkmm/paned.h>
#include <gtkmm/popover.h>
#include <gtkmm/revealer.h>
#include <gtkmm/spinbutton.h>
#include <gtkmm/stack.h>
#include <gtkmm/togglebutton.h>

namespace canopy::ui {
class FrameEditor;
class SlotRow;
class TxPane final : public Gtk::Box {
public:
    TxPane(CanopySession&, AppSettings&, Gtk::Paned&);
    void update(const SessionSnapshot&);
    void compose(const CanFrame&, bool periodic);

private:
    void layout();
    void send(const CanFrame&);
    void rebuild_favorites();
    void rebuild_recent();
    void edit_slot(int slot, const std::optional<CanFrame>& frame = {});
    void close_editor();
    CanopySession& session_;
    AppSettings& settings_;
    Gtk::Paned& split_;
    Gtk::ToggleButton open_;
    Gtk::Stack tabs_;
    // Single
    FrameEditor* single_{};
    Gtk::Box favorites_{Gtk::Orientation::HORIZONTAL, 6};
    Gtk::Label favorites_empty_;
    Gtk::MenuButton star_, recent_;
    Gtk::Entry* star_name_{};
    Gtk::Box recent_list_{Gtk::Orientation::VERTICAL, 2};
    // Periodic
    Gtk::Label engine_, usage_, hint_;
    Gtk::Button stop_{"全部停止"}, add_slot_;
    Gtk::Revealer editor_reveal_;
    Gtk::Label editor_title_;
    Gtk::SpinButton period_;
    FrameEditor* periodic_{};
    int editing_slot_{-1};
    std::array<SlotRow*, 8> rows_{};
};
} // namespace canopy::ui
