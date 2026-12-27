#pragma once
#include "canopy/devices/lingkong.h"
#include "canopy/ui/device_ui.h"

namespace canopy::ui {
std::shared_ptr<const IDeviceUiPlugin> make_lingkong_ui();
DeviceDetailPanelBase* make_lingkong_detail_panel(CanopySession&, const DeviceInstanceSnapshot&);

namespace lingkong {
inline const char* protocol_name(LingKongProtocol p) {
    return p == LingKongProtocol::V240 ? "V2.40" : p == LingKongProtocol::V236 ? "V2.36" : "探测中";
}
inline bool editing(Gtk::Widget& w) {
    return (w.get_state_flags() & Gtk::StateFlags::FOCUS_WITHIN) != Gtk::StateFlags{};
}
inline constexpr uint32_t counts[]{65536, 32768, 16384};
} // namespace lingkong
} // namespace canopy::ui
