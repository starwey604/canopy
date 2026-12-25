#include "canopy/ui/device_ui.h"
#include "canopy/ui/dual_track_slider.h"
#include "../../ui/widgets.h"
#include <gtkmm/togglebutton.h>
#include <gtkmm/scrolledwindow.h>
#include <gtkmm/dropdown.h>

namespace canopy::ui {
namespace {
std::string default_name(uint32_t id) {
    return std::format("电机 #{}", id);
}
} // namespace
class DamiaoMotorCard final : public DeviceCardBase {
    CanopySession& session_;
    uint64_t id_;
    Gtk::Label state_, reason_;
    Gtk::ToggleButton enable_{"使能"};
    Gtk::Button zero_{"设零"}, remove_{"×"};
    std::array<Gtk::Label, 4> values_;
    DualTrackSlider slider_;
    Gtk::SpinButton kp_, kd_, vel_, torque_;
    bool armed_{};
    void send(double value) {
        if (armed_)
            session_.send_device_command(id_,
                                         DamiaoCommand{MotorTarget{value, vel_.get_value(), kp_.get_value(),
                                                                   kd_.get_value(), torque_.get_value()}});
    }

public:
    DamiaoMotorCard(CanopySession& session, const DeviceInstanceSnapshot& dev)
        : DeviceCardBase(Gtk::Orientation::VERTICAL, 7), session_(session), id_(dev.instance_id),
          slider_(std::static_pointer_cast<const DamiaoState>(dev.state)->profile.soft_limits) {
        auto& m = *std::static_pointer_cast<const DamiaoState>(dev.state);
        add_css_class("canopy-surface");
        add_css_class("canopy-card");
        set_size_request(340, -1);
        auto& header = box();
        header.append(icon("motor", 20));
        auto& title = label(m.name, "canopy-heading");
        title.set_tooltip_text(m.name);
        expand(title);
        header.append(title);
        header.append(label(m.profile.model, "canopy-pill-wisp"));
        header.append(state_);
        header.append(enable_);
        header.append(zero_);
        header.append(remove_);
        remove_.set_tooltip_text("移除电机");
        append(header);
        auto& info = box();
        info.set_size_request(-1, 31);
        info.append(label(std::format("TX 0x{:02X}  ·  RX 0x{:02X}", m.tx_id, m.rx_id), "canopy-mono"));
        reason_.add_css_class("canopy-banner-warn");
        expand(reason_);
        info.append(reason_);
        append(info);
        auto& metrics = box(4);
        metrics.add_css_class("canopy-metrics");
        metrics.set_homogeneous(true);
        const char* names[] = {"位置", "速度", "力矩", "温度"};
        for (unsigned i = 0; i < 4; ++i) {
            auto& column = box(3, Gtk::Orientation::VERTICAL);
            column.append(label(names[i], "canopy-muted"));
            values_[i].set_xalign(0);
            values_[i].add_css_class("canopy-mono");
            column.append(values_[i]);
            metrics.append(column);
        }
        append(metrics);
        append(slider_);
        auto& params = box();
        params.set_homogeneous(true);
        auto param = [&](Gtk::SpinButton& spin, const char* title, double min, double max, double step,
                         int digits, double val) {
            auto& column = box(4, Gtk::Orientation::VERTICAL);
            column.append(label(title, "canopy-muted"));
            numeric(spin, min, max, step, digits, std::clamp(val, min, max));
            spin.set_width_chars(5);
            spin.signal_value_changed().connect([this] {
                if (armed_) {
                    auto s = session_.snapshot();
                    auto it = std::ranges::find(s.devices, id_, &DeviceInstanceSnapshot::instance_id);
                    if (it != s.devices.end() && it->enabled)
                        send(std::static_pointer_cast<const DamiaoState>(it->state)->target.p_des);
                }
            });
            column.append(spin);
            params.append(column);
        };
        auto& r = m.profile.soft_limits;
        param(kp_, "Kp", r.kp_min, r.kp_max, 1, 1, 10);
        param(kd_, "Kd", r.kd_min, r.kd_max, .05, 2, .5);
        param(vel_, "Vel · rad/s", r.v_min, r.v_max, .1, 2, 0);
        param(torque_, "Torque · N·m", r.t_min, r.t_max, .05, 2, 0);
        append(params);
        slider_.changed.connect([this](double p) { send(p); });
        // Only a click may arm. Updating the toggle from a snapshot must never transmit.
        enable_.signal_clicked().connect([this] { session_.set_device_enabled(id_, enable_.get_active()); });
        zero_.signal_clicked().connect(
            [this] { session_.send_device_command(id_, DamiaoCommand{DamiaoSetZero{}}); });
        remove_.signal_clicked().connect([this] { session_.unbind_device(id_); });
    }
    void update(const SessionSnapshot& s, const DeviceInstanceSnapshot& dev) override {
        auto& m = *std::static_pointer_cast<const DamiaoState>(dev.state);
        auto t = m.telemetry;
        bool fault = dev.faulted;
        bool online = s.connected && s.channel_started;
        text(state_, !online ? "离线" : fault ? "故障" : m.enabled ? "已使能" : "未使能");
        pill(state_, !online ? "idle" : fault ? "err" : m.enabled ? "ok" : "idle");
        const char* action = m.enabled ? "失能" : "使能";
        if (enable_.get_label() != action)
            enable_.set_label(action);
        enable_.set_active(m.enabled);
        style(enable_, "canopy-primary", !m.enabled);
        enable_.set_sensitive(m.enabled || (can_send(s) && !fault));
        zero_.set_sensitive(can_send(s) && !fault);
        remove_.set_sensitive(!upgrading(s) && !m.enabled);
        reason_.set_visible(!m.disarmed_reason.empty());
        text(reason_, m.disarmed_reason);
        text(values_[0], t ? std::format("{:+.3f} rad", t->pos) : "—");
        text(values_[1], t ? std::format("{:+.2f} rad/s", t->vel) : "—");
        text(values_[2], t ? std::format("{:+.2f} N·m", t->torque) : "—");
        text(values_[3], t ? std::format("{} / {} °C", t->t_mos, t->t_rotor) : "—");
        bool was_armed = armed_;
        armed_ = m.enabled && can_send(s) && !fault;
        if (was_armed && !armed_) {
            vel_.set_value(0);
            torque_.set_value(0);
        }
        for (auto* spin : {&kp_, &kd_, &vel_, &torque_})
            spin->set_sensitive(armed_);
        slider_.update(m.target.p_des, t ? std::optional(t->pos) : std::nullopt, armed_);
    }
};
class DamiaoForm final : public DeviceBindForm {
    Gtk::Entry name_, tx_, rx_;
    Gtk::Label error_;
    Gtk::DropDown model_{std::vector<Glib::ustring>{"DM4310", "DM4340", "DM4340P"}};

public:
    DamiaoForm(CanopySession& session, std::function<void()> close)
        : DeviceBindForm(Gtk::Orientation::VERTICAL, 9) {
        auto& form = *this;
        form.set_margin(10);
        auto field = [&](const char* title, Gtk::Widget& input) {
            auto& row = box();
            auto& l = label(title);
            l.set_size_request(110, -1);
            row.append(l);
            input.set_hexpand(true);
            row.append(input);
            form.append(row);
        };
        field("名称", name_);
        field("设备配置", model_);
        tx_.set_name("motor-tx");
        rx_.set_name("motor-rx");
        field("TX ID", tx_);
        field("RX / Master ID", rx_);
        name_.set_text(default_name(1));
        tx_.set_text("0x01");
        rx_.set_text("0x11");
        auto& ok = *Gtk::make_managed<Gtk::Button>("确认绑定");
        ok.add_css_class("canopy-primary");
        error_.add_css_class("canopy-banner-warn");
        form.append(error_);
        form.append(ok);
        ok.signal_clicked().connect([this, &session, close = std::move(close)] {
            auto tx = parse_id(tx_.get_text().raw()), rx = parse_id(rx_.get_text().raw());
            const DeviceProfile* presets[] = {&DeviceProfile::dm4310(), &DeviceProfile::dm4340(),
                                              &DeviceProfile::dm4340p()};
            auto i = model_.get_selected();
            if (tx && rx && i < std::size(presets) &&
                session.bind_device("damiao", name_.get_text(), DamiaoBindConfig{*presets[i], *tx, *rx}))
                close();
            else {
                error_.set_text("请检查名称、标准帧 ID 或重复绑定");
                error_.show();
            }
        });
        error_.hide();
        signal_map().connect([this] { error_.hide(); });
    }
    bool prefill(const CanFrame& f) override {
        bool feedback = looks_like_damiao_feedback(f);
        bool received = f.source == FrameSource::Rx;
        auto tx = feedback ? (f.data[0] & 15u) : received && f.id > 0x10 ? f.id - 0x10 : f.id;
        auto rx = received ? f.id : tx + 0x10;
        name_.set_text(default_name(tx));
        tx_.set_text(std::format("0x{:02X}", tx));
        rx_.set_text(std::format("0x{:02X}", rx));
        return true;
    }
};
class DamiaoUi final : public IDeviceUiPlugin {
public:
    std::string_view family_id() const noexcept override { return "damiao"; }
    DeviceBindForm* create_bind_form(CanopySession& s, std::function<void()> close) const override {
        return Gtk::make_managed<DamiaoForm>(s, std::move(close));
    }
    DeviceCardBase* create_card(CanopySession& s, const DeviceInstanceSnapshot& dev) const override {
        return Gtk::make_managed<DamiaoMotorCard>(s, dev);
    }
};
std::shared_ptr<const IDeviceUiPlugin> make_damiao_ui() {
    return std::make_shared<DamiaoUi>();
}
} // namespace canopy::ui
