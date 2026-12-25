#include "wire.h"
#include "canopy/ui/device_ui.h"
#include "canopy/ui/dual_track_slider.h"
#include "../../ui/widgets.h"
#include <gtkmm/dropdown.h>
#include <gtkmm/togglebutton.h>

namespace canopy::ui {
namespace {
class DjiBindForm final : public DeviceBindForm {
    Gtk::Entry name_;
    Gtk::DropDown model_{std::vector<Glib::ustring>{"C610 / M2006", "C620 / M3508", "GM6020"}};
    Gtk::DropDown drive_{std::vector<Glib::ustring>{"电流环 (0x1FE/0x2FE)", "电压环 (0x1FF/0x2FF)"}};
    Gtk::SpinButton id_;
    Gtk::Label preview_, error_;
    DjiBindConfig config() const {
        auto m = DjiModel(model_.get_selected());
        return {m, uint8_t(id_.get_value_as_int()),
                m == DjiModel::GM6020 ? DjiDriveMode(drive_.get_selected()) : DjiDriveMode::Current};
    }
    void refresh() {
        bool gm = model_.get_selected() == 2;
        id_.set_range(1, gm ? 7 : 8);
        drive_.get_parent()->set_visible(gm);
        auto c = config();
        name_.set_placeholder_text(std::format("{} #{}", dji_spec(c.model).name, c.id));
        preview_.set_text(dji_binding(c));
        error_.hide();
    }

public:
    DjiBindForm(CanopySession& session, std::function<void()> close)
        : DeviceBindForm(Gtk::Orientation::VERTICAL, 8) {
        set_margin(10);
        auto field = [&](const char* title, Gtk::Widget& input) {
            auto& row = box();
            row.append(label(title));
            input.set_hexpand(true);
            row.append(input);
            append(row);
        };
        numeric(id_, 1, 8, 1, 0, 1);
        field("名称", name_);
        field("型号", model_);
        field("ESC ID", id_);
        drive_.set_tooltip_text("GM6020 电流环需要固件 1.0.11.2 或更新版本");
        field("驱动模式", drive_);
        append(preview_);
        error_.set_text("绑定失败：请检查 ESC ID 和发送槽位");
        error_.add_css_class("canopy-banner-warn");
        append(error_);
        auto& ok = *Gtk::make_managed<Gtk::Button>("确认绑定");
        ok.add_css_class("canopy-primary");
        append(ok);
        ok.signal_clicked().connect([this, &session, close = std::move(close)] {
            auto n = name_.get_text();
            if (n.empty())
                n = name_.get_placeholder_text();
            if (session.bind_device("dji_rm", n, config()))
                close();
            else
                error_.show();
        });
        auto changed = [this] { refresh(); };
        model_.property_selected().signal_changed().connect(changed);
        drive_.property_selected().signal_changed().connect(changed);
        id_.signal_value_changed().connect(changed);
        refresh();
    }
    bool prefill(const CanFrame& f) override {
        if (!dji::feedback(f))
            return false;
        bool gm = f.id >= 0x205;
        model_.set_selected(gm ? 2 : f.data[6] ? 1 : 0);
        drive_.set_selected(0);
        id_.set_value(f.id - (gm ? 0x204 : 0x200));
        name_.set_text("");
        return true;
    }
};
class DjiMotorCard final : public DeviceCardBase {
    CanopySession& session_;
    uint64_t id_;
    Gtk::Label state_, reason_, unit_;
    Gtk::ToggleButton enable_{"使能"};
    Gtk::Button zero_{"设零"}, remove_{"×"};
    Gtk::DropDown mode_{std::vector<Glib::ustring>{"直控", "速度 PID", "位置 PID"}};
    DualTrackSlider slider_{MotorRanges{.p_min = -32,
                                        .p_max = 32,
                                        .v_min = 0,
                                        .v_max = 0,
                                        .t_min = 0,
                                        .t_max = 0,
                                        .kp_min = 0,
                                        .kp_max = 0,
                                        .kd_min = 0,
                                        .kd_max = 0}};
    Gtk::SpinButton target_;
    std::array<Gtk::Label, 4> metrics_;
    std::array<Gtk::SpinButton, 5> params_;
    bool syncing_{};
    static auto tuning_values(const DjiTuning& t) {
        return std::array{t.pos_kp, t.vel_kp, t.vel_ki, t.vel_kd, t.soft_output_limit};
    }
    static bool editing(const Gtk::SpinButton& spin) {
        return (spin.get_state_flags() & Gtk::StateFlags::FOCUS_WITHIN) != Gtk::StateFlags{};
    }
    void send(DjiCommand c) {
        if (!syncing_)
            session_.send_device_command(id_, std::move(c));
    }

public:
    DjiMotorCard(CanopySession& session, const DeviceInstanceSnapshot& dev)
        : DeviceCardBase(Gtk::Orientation::VERTICAL, 7), session_(session), id_(dev.instance_id) {
        auto& s = *std::static_pointer_cast<const DjiState>(dev.state);
        add_css_class("canopy-surface");
        add_css_class("canopy-card");
        auto& head = box();
        head.append(icon("motor", 20));
        auto& title = label(dev.name, "canopy-heading");
        expand(title);
        head.append(title);
        head.append(label(dev.model.substr(dev.model.find('/') + 1), "canopy-pill-wisp"));
        head.append(state_);
        head.append(enable_);
        head.append(zero_);
        head.append(remove_);
        append(head);
        append(label(dev.binding_summary, "canopy-mono"));
        reason_.add_css_class("canopy-banner-warn");
        append(reason_);
        auto& row = box(6);
        row.set_homogeneous(true);
        row.add_css_class("canopy-metrics");
        const char* names[] = {"角度", "转速", "电流 / 力矩", "温度"};
        for (size_t i = 0; i < 4; ++i) {
            auto& col = box(2, Gtk::Orientation::VERTICAL);
            col.append(label(names[i], "canopy-muted"));
            metrics_[i].set_xalign(0);
            col.append(metrics_[i]);
            row.append(col);
        }
        append(row);
        auto& control = box();
        control.append(mode_);
        control.append(unit_);
        numeric(target_, -32, 32, .05, 2, 0);
        control.append(target_);
        append(control);
        append(slider_);
        auto& gains = box(4);
        const char* captions[] = {"Pos Kp", "Vel Kp", "Vel Ki", "Vel Kd", "限幅"};
        const auto values = tuning_values(s.tuning);
        for (size_t i = 0; i < 5; ++i) {
            auto& col = box(2, Gtk::Orientation::VERTICAL);
            auto& p = params_[i];
            col.append(label(captions[i], "canopy-muted"));
            numeric(p, 0, i == 4 ? (dji::voltage(s.config) ? 25000 : dji_spec(s.config.model).amps) : 25000,
                    i == 3 ? .0001 : .05, i == 3 ? 5 : 2, values[i]);
            p.set_width_chars(4);
            p.set_max_width_chars(6);
            col.append(p);
            gains.append(col);
            p.signal_value_changed().connect([this] {
                send(DjiTuning{params_[0].get_value(), params_[1].get_value(), params_[2].get_value(),
                               params_[3].get_value(), params_[4].get_value()});
            });
        }
        append(gains);
        enable_.signal_clicked().connect([this] { session_.set_device_enabled(id_, enable_.get_active()); });
        zero_.signal_clicked().connect([this] { send(DjiSetZero{}); });
        remove_.signal_clicked().connect([this] { session_.unbind_device(id_); });
        mode_.property_selected().signal_changed().connect(
            [this] { send(DjiControlMode(mode_.get_selected())); });
        target_.signal_value_changed().connect([this] { send(DjiTarget{target_.get_value()}); });
        slider_.changed.connect([this](double v) { send(DjiTarget{v}); });
    }
    void update(const SessionSnapshot& session, const DeviceInstanceSnapshot& dev) override {
        syncing_ = true;
        auto& s = *std::static_pointer_cast<const DjiState>(dev.state);
        bool online = session.connected && session.channel_started, ready = can_send(session) && !dev.faulted,
             active = ready && dev.enabled;
        text(state_, !online ? "离线" : dev.faulted ? "故障" : dev.enabled ? "已使能" : "未使能");
        pill(state_, dev.faulted ? "err" : dev.enabled ? "ok" : "idle");
        enable_.set_label(dev.enabled ? "失能" : "使能");
        enable_.set_active(dev.enabled);
        enable_.set_sensitive(ready || dev.enabled);
        zero_.set_sensitive(ready && s.measured);
        remove_.set_sensitive(!dev.enabled && !upgrading(session));
        text(reason_, dev.faulted ? dev.fault_text : dev.disarmed_reason);
        reason_.set_visible(!reason_.get_text().empty());
        text(metrics_[0], s.measured ? std::format("{:.3f} rad\nraw {}", s.position, s.raw_angle) : "—");
        text(metrics_[1], s.measured ? std::format("{} rpm\n{:.2f} rad/s", s.rpm, s.velocity) : "—");
        text(metrics_[2], s.measured ? std::format("{:.2f} A\n{:.2f} N·m", s.current, s.torque) : "—");
        text(metrics_[3], s.measured && s.config.model != DjiModel::C610_M2006
                              ? std::format("{} °C", s.temperature)
                              : "—");
        mode_.set_selected(unsigned(s.mode));
        mode_.set_sensitive(ready);
        bool pos = s.mode == DjiControlMode::Position, vel = s.mode == DjiControlMode::Velocity;
        text(unit_, vel ? "目标 · rad/s" : dji::voltage(s.config) ? "目标 · 电压原码" : "目标 · A");
        unit_.set_visible(!pos);
        target_.set_visible(!pos);
        target_.set_sensitive(active);
        double limit = vel ? 100. : s.tuning.soft_output_limit;
        double lower, upper;
        target_.get_range(lower, upper);
        if (lower != -limit || upper != limit)
            target_.set_range(-limit, limit);
        if (!active || !editing(target_))
            target_.set_value(s.target);
        slider_.set_visible(pos);
        if (pos)
            slider_.update(s.target, s.measured ? std::optional(s.position) : std::nullopt, active);
        const auto values = tuning_values(s.tuning);
        for (size_t i = 0; i < 5; ++i) {
            if (!editing(params_[i]))
                params_[i].set_value(values[i]);
            params_[i].set_sensitive(ready);
        }
        syncing_ = false;
    }
};
class DjiUi final : public IDeviceUiPlugin {
public:
    std::string_view family_id() const noexcept override { return "dji_rm"; }
    DeviceBindForm* create_bind_form(CanopySession& s, std::function<void()> close) const override {
        return Gtk::make_managed<DjiBindForm>(s, std::move(close));
    }
    DeviceCardBase* create_card(CanopySession& s, const DeviceInstanceSnapshot& d) const override {
        return Gtk::make_managed<DjiMotorCard>(s, d);
    }
};
} // namespace
std::shared_ptr<const IDeviceUiPlugin> make_dji_rm_ui() {
    return std::make_shared<DjiUi>();
}
} // namespace canopy::ui
