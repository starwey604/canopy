#pragma once
#include "canopy/session.h"
#include <gtkmm/box.h>
namespace canopy::ui {
// Factories return GTK-managed widgets; the view parents them immediately.
class DeviceCardBase : public Gtk::Box {
public:
    using Gtk::Box::Box;
    virtual void update(const SessionSnapshot&, const DeviceInstanceSnapshot&) = 0;
};
class DeviceBindForm : public Gtk::Box {
public:
    using Gtk::Box::Box;
    virtual bool prefill(const CanFrame&) = 0;
};
class IDeviceUiPlugin {
public:
    virtual ~IDeviceUiPlugin() = default;
    virtual std::string_view family_id() const noexcept = 0;
    virtual DeviceCardBase* create_card(CanopySession&, const DeviceInstanceSnapshot&) const = 0;
    virtual DeviceBindForm* create_bind_form(CanopySession&, std::function<void()> close) const = 0;
};
class DeviceUiRegistry {
public:
    void register_plugin(std::shared_ptr<const IDeviceUiPlugin>);
    const IDeviceUiPlugin* find(std::string_view id) const;

private:
    std::vector<std::shared_ptr<const IDeviceUiPlugin>> plugins_;
};
const DeviceUiRegistry& default_device_ui_registry();
} // namespace canopy::ui
