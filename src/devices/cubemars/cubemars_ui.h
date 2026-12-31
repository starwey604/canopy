#pragma once
#include "canopy/devices/cubemars.h"
#include "canopy/ui/device_ui.h"
#include "../../ui/widgets.h"
#include <gtkmm/checkbutton.h>

namespace canopy::ui {
std::shared_ptr<const IDeviceUiPlugin> make_cubemars_ui();
DeviceDetailPanelBase* make_cubemars_detail_panel(CanopySession&, const DeviceInstanceSnapshot&);

namespace cubemars {
inline bool editing(Gtk::Widget& w) {
    return (w.get_state_flags() & Gtk::StateFlags::FOCUS_WITHIN) != Gtk::StateFlags{};
}

class LimitsEditor final : public Gtk::Box {
    Gtk::CheckButton custom_{"自定义量程与电机参数"};
    std::array<Gtk::SpinButton, 9> fields_;
    CubeMarsModel model_{};

    void fill(const CubeMarsLimits& l) {
        double values[]{l.p_max, l.v_max, l.t_max, l.kp_max, l.kd_max, l.i_max, l.kt, l.gear_ratio,
                        double(l.pole_pairs)};
        for (size_t i = 0; i < fields_.size(); ++i)
            fields_[i].set_value(values[i]);
    }

public:
    explicit LimitsEditor(const CubeMarsBindConfig& binding = {})
        : Gtk::Box(Gtk::Orientation::VERTICAL, 5), model_(binding.model) {
        append(custom_);
        custom_.set_active(binding.config.custom_limits.has_value());
        constexpr const char* names[]{"P_MAX", "V_MAX", "T_MAX", "KP_MAX", "KD_MAX",
                                      "I_MAX", "Kt",    "减速比", "极对数"};
        constexpr const char* units[]{"rad", "rad/s", "N·m", "", "", "A", "N·m/A", ":1", ""};
        auto& grid = box(5, Gtk::Orientation::VERTICAL);
        for (size_t i = 0; i < fields_.size(); i += 2) {
            auto& pair = box(8);
            pair.set_homogeneous(true);
            for (size_t j = i; j < std::min(i + 2, fields_.size()); ++j) {
                auto& cell = box(2, Gtk::Orientation::VERTICAL);
                cell.append(label(std::format("{} {}", names[j], units[j]), "canopy-muted"));
                auto& spin = fields_[j];
                spin.set_name(std::string("cm-") + names[j]);
                if (j == 8)
                    numeric(spin, 1, 64, 1, 0, 14);
                else if (j == 6)
                    numeric(spin, 0.001, 100.0, 0.01, 4, 0.5);
                else
                    numeric(spin, 0.001, 1e6, 0.1, 2, 1.0);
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

    void set_model(CubeMarsModel model) {
        model_ = model;
        if (!custom_.get_active())
            fill(cm::preset(model).limits);
    }

    void on_change(const sigc::slot<void()>& fn) {
        custom_.signal_toggled().connect(fn);
        for (auto& f : fields_)
            f.signal_value_changed().connect(fn);
    }

    std::optional<CubeMarsLimits> value() const {
        if (!custom_.get_active())
            return {};
        return CubeMarsLimits{
            fields_[0].get_value(),          fields_[1].get_value(),          fields_[2].get_value(),
            fields_[3].get_value(),          fields_[4].get_value(),          fields_[5].get_value(),
            fields_[6].get_value(),          fields_[7].get_value(),          uint8_t(fields_[8].get_value_as_int()),
        };
    }
};
} // namespace cubemars
} // namespace canopy::ui
