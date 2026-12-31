#include "canopy/ui/device_ui.h"
#include "cubemars/cubemars_ui.h"
#include "lingkong/lingkong_ui.h"
#include "robstride/robstride_ui.h"
namespace canopy::ui {
std::shared_ptr<const IDeviceUiPlugin> make_damiao_ui();
std::shared_ptr<const IDeviceUiPlugin> make_dji_rm_ui();
void DeviceUiRegistry::register_plugin(std::shared_ptr<const IDeviceUiPlugin> p) {
    if (!p || find(p->family_id()))
        throw std::invalid_argument("Invalid or duplicate UI plugin");
    plugins_.push_back(std::move(p));
}
const IDeviceUiPlugin* DeviceUiRegistry::find(std::string_view id) const {
    for (auto& p : plugins_)
        if (p->family_id() == id)
            return p.get();
    return nullptr;
}
const DeviceUiRegistry& default_device_ui_registry() {
    static const auto r = [] {
        DeviceUiRegistry reg;
        reg.register_plugin(make_damiao_ui());
        reg.register_plugin(make_dji_rm_ui());
        reg.register_plugin(make_lingkong_ui());
        reg.register_plugin(make_robstride_ui());
        reg.register_plugin(make_cybergear_ui());
        reg.register_plugin(make_cubemars_ui());
        return reg;
    }();
    return r;
}
} // namespace canopy::ui
