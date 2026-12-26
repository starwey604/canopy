#pragma once
#include "canopy/ui/device_ui.h"
#include "../../ui/widgets.h"

namespace canopy::ui {
DeviceDetailPanelBase* make_damiao_detail(CanopySession&, const DeviceInstanceSnapshot&);
inline std::optional<uint32_t> motor_id(std::string_view s) {
    if (s.starts_with("0x") || s.starts_with("0X") || s.find_first_of("abcdefABCDEF") != s.npos)
        return parse_id(s);
    uint32_t v{};
    auto [end, err] = std::from_chars(s.data(), s.data() + s.size(), v);
    if (err != std::errc{} || end != s.data() + s.size())
        return {};
    return v;
}
inline std::string firmware(const DamiaoState& m) {
    if (m.has_param(14) && m.has_param(36))
        return std::format("FW {}.{:02}", m.params[14].raw, m.params[36].raw);
    return m.profile.model;
}
inline bool editing(Gtk::Widget& w) {
    return (w.get_state_flags() & Gtk::StateFlags::FOCUS_WITHIN) != Gtk::StateFlags{};
}
} // namespace canopy::ui
