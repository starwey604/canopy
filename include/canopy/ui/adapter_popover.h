#pragma once
#include "canopy/session.h"
#include "canopy/ui/app_settings.h"
#include <gtkmm/popover.h>
#include <gtkmm/dropdown.h>
#include <gtkmm/checkbutton.h>
#include <gtkmm/switch.h>
#include <gtkmm/label.h>
#include <gtkmm/button.h>

namespace canopy::ui {
class AdapterPopover final : public Gtk::Popover {
public:
    AdapterPopover(CanopySession&, AppSettings&);
    void update(const SessionSnapshot&);
    void open();
    // Refresh the adapter list; keeps the dropdown model when nothing changed.
    void enumerate();
    const std::vector<AdapterDescriptor>& adapters() const noexcept { return list_; }
    // Connect to `id` with the settings shown in the popover (initially the last used ones).
    bool connect_to(const std::string& id);

private:
    void apply(const CanBitrateConfig&);
    bool connect_selected();
    CanopySession& session_;
    AppSettings& settings_;
    std::vector<AdapterDescriptor> list_;
    std::vector<Glib::ustring> names_;
    Gtk::DropDown adapter_, nominal_, data_, nominal_sp_, data_sp_;
    Gtk::Switch fd_;
    Gtk::CheckButton listen_{"只听模式"}, loop_{"内部回环"};
    Gtk::Label actual_;
    Gtk::Button connect_{"连接"}, refresh_;
};
} // namespace canopy::ui
