#pragma once
#include "canopy/session.h"
#include <gtkmm/box.h>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace canopy::ui {

struct DeviceBrandMeta {
    std::string family_id;      // e.g. "damiao", "dji_rm", "cybergear"
    std::string display_name;   // e.g. "达妙 Damiao"
    std::string subtitle;       // e.g. "关节电机 · MIT / 位置 / 速度 / 力位"
    std::string protocol_tag;   // e.g. "CAN / CAN FD"
    std::string image_resource; // Optional GResource path, e.g. "/org/wispcan/canopy/brands/damiao.png"
    std::string icon_name;      // Fallback symbolic icon, e.g. "canopy-motor-symbolic"
    std::string monogram;       // 2-4 char badge text when photo asset not bundled, e.g. "DM", "DJI"
    bool available{false};      // true if backed by an active IDeviceUiPlugin
};

// Full-width single-row motor control bar.
class DeviceCardBase : public Gtk::Box {
public:
    using Gtk::Box::Box;
    virtual void update(const SessionSnapshot&, const DeviceInstanceSnapshot&) = 0;
    // Emitted when the user clicks the "详情" button on the motor bar.
    sigc::signal<void()> detail_requested;
};

// Step 2 brand creation form hosted inside ModalDialogHost.
class DeviceBindForm : public Gtk::Box {
public:
    using Gtk::Box::Box;
    virtual bool prefill(const CanFrame&) = 0;
    // Called when the Step 2 modal page becomes active to focus the primary input field.
    virtual void focus_initial() {}
};

// Left-pane brand-specific parameter settings card hosted inside DeviceDetailWindow.
class DeviceDetailPanelBase : public Gtk::Box {
public:
    using Gtk::Box::Box;
    virtual void update(const SessionSnapshot&, const DeviceInstanceSnapshot&) = 0;
    virtual bool supports_offline_edits() const { return false; }
    // Called right before the Detail window closes (e.g. cancel pending register read-all).
    virtual void on_window_closing() {}
};

class IDeviceUiPlugin {
public:
    virtual ~IDeviceUiPlugin() = default;
    virtual std::string_view family_id() const noexcept = 0;
    virtual DeviceBrandMeta brand_meta() const = 0;
    virtual DeviceCardBase* create_card(CanopySession&, const DeviceInstanceSnapshot&) const = 0;
    virtual DeviceBindForm* create_bind_form(CanopySession&, std::function<void()> close) const = 0;
    virtual DeviceDetailPanelBase* create_detail_panel(CanopySession&,
                                                       const DeviceInstanceSnapshot&) const {
        return nullptr;
    }
};

class DeviceUiRegistry {
public:
    void register_plugin(std::shared_ptr<const IDeviceUiPlugin>);
    const IDeviceUiPlugin* find(std::string_view id) const;
    const auto& plugins() const noexcept { return plugins_; }

private:
    std::vector<std::shared_ptr<const IDeviceUiPlugin>> plugins_;
};

const DeviceUiRegistry& default_device_ui_registry();

} // namespace canopy::ui
