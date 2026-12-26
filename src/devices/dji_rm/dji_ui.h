#pragma once
#include "canopy/ui/device_ui.h"
#include "canopy/devices/dji_rm.h"

namespace canopy::ui {
inline constexpr auto drive_error = "切换失败，请检查目标 TX 槽位是否被占用及总线状态。";
Gtk::Box& make_no_response_banner(std::function<void()> switch_to_voltage);
DeviceDetailPanelBase* make_dji_detail_panel(CanopySession&, const DeviceInstanceSnapshot&);
}
