#pragma once
#include "canopy/devices/robstride.h"
#include "canopy/ui/device_ui.h"
#include "../../ui/widgets.h"
#include <gtkmm/checkbutton.h>

namespace canopy::ui {
std::shared_ptr<const IDeviceUiPlugin> make_robstride_ui();
std::shared_ptr<const IDeviceUiPlugin> make_cybergear_ui();
DeviceDetailPanelBase* make_robstride_detail_panel(CanopySession&, const DeviceInstanceSnapshot&);

namespace robstride {
inline bool editing(Gtk::Widget& w) {
    return (w.get_state_flags() & Gtk::StateFlags::FOCUS_WITHIN) != Gtk::StateFlags{};
}
inline std::string uid(std::span<const uint8_t, 8> bytes) {
    std::string out;
    for (auto b : bytes)
        std::format_to(std::back_inserter(out), "{:02X}", b);
    return out;
}
inline void update_zero(Gtk::Button& button, const RobStrideState& m, bool idle, bool cybergear = false) {
    bool pp = !cybergear && (m.mode == RobStrideControlMode::PositionPP || m.params[5] == 1);
    button.set_sensitive(idle && m.synced && !m.enabled && !m.faulted && !pp);
    const char* tip = pp ? "PP 模式不支持标零" : "将当前位置设为机械零位";
    if (button.get_tooltip_text() != tip)
        button.set_tooltip_text(tip);
}

class LimitsEditor final : public Gtk::Box {
    Gtk::CheckButton custom_{"自定义量程覆盖"};
    std::array<Gtk::SpinButton, 6> fields_;
    RobStrideModel model_{};
    void fill(RobStrideLimits l) {
        double values[]{l.p_max, l.v_max, l.t_max, l.kp_max, l.kd_max, l.i_max};
        for (size_t i = 0; i < fields_.size(); ++i)
            fields_[i].set_value(values[i]);
    }

public:
    explicit LimitsEditor(const RobStrideBindConfig& binding = {})
        : Gtk::Box(Gtk::Orientation::VERTICAL, 5), model_(binding.model) {
        append(custom_);
        custom_.set_active(binding.config.custom_limits.has_value());
        constexpr const char* names[]{"P_MAX", "V_MAX", "T_MAX", "KP_MAX", "KD_MAX", "I_MAX"};
        constexpr const char* units[]{"rad", "rad/s", "N·m", "", "", "A"};
        auto& grid = box(5, Gtk::Orientation::VERTICAL);
        for (size_t i = 0; i < fields_.size(); i += 2) {
            auto& pair = box(8);
            pair.set_homogeneous(true);
            for (auto j : {i, i + 1}) {
                auto& cell = box(2, Gtk::Orientation::VERTICAL);
                cell.append(label(std::format("{} {}", names[j], units[j]), "canopy-muted"));
                auto& spin = fields_[j];
                spin.set_name(names[j]);
                numeric(spin, .001, 1e6, .1, 3, 1);
                spin.set_width_chars(7);
                spin.set_max_width_chars(10);
                cell.append(spin);
                pair.append(cell);
            }
            grid.append(pair);
        }
        append(grid);
        fill(binding.limits());
        grid.set_sensitive(custom_.get_active());
        custom_.signal_toggled().connect([this, &grid] {
            grid.set_sensitive(custom_.get_active());
            set_model(model_);
        });
    }
    void set_model(RobStrideModel model) {
        model_ = model;
        if (!custom_.get_active())
            fill(rs::preset(model).limits);
    }
    void on_change(const sigc::slot<void()>& fn) {
        custom_.signal_toggled().connect(fn);
        for (auto& f : fields_)
            f.signal_value_changed().connect(fn);
    }
    std::optional<RobStrideLimits> value() const {
        if (!custom_.get_active())
            return {};
        return RobStrideLimits{fields_[0].get_value(), fields_[1].get_value(), fields_[2].get_value(),
                               fields_[3].get_value(), fields_[4].get_value(), fields_[5].get_value()};
    }
};
} // namespace robstride
} // namespace canopy::ui
