#include "canopy/ui/devices_view.h"
#include "canopy/ui/dual_track_slider.h"
#include "widgets.h"
#include <gtkmm/scrolledwindow.h>
#include <gtkmm/dropdown.h>

namespace canopy::ui {
namespace {
std::string default_name(uint32_t id) {
    return std::format("电机 #{}", id);
}
} // namespace
class MotorCard final : public Gtk::Box {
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
            session_.set_motor_target(
                id_, {value, vel_.get_value(), kp_.get_value(), kd_.get_value(), torque_.get_value()});
    }

public:
    MotorCard(CanopySession& session, const MotorInstance& m)
        : Gtk::Box(Gtk::Orientation::VERTICAL, 7), session_(session), id_(m.instance_id),
          slider_(m.profile.soft_limits) {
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
                    auto it = std::ranges::find(s.motors, id_, &MotorInstance::instance_id);
                    if (it != s.motors.end() && it->enabled)
                        send(it->target.p_des);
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
        enable_.signal_clicked().connect([this] { session_.set_motor_enabled(id_, enable_.get_active()); });
        zero_.signal_clicked().connect([this] { session_.set_motor_zero(id_); });
        remove_.signal_clicked().connect([this] { session_.unbind_motor(id_); });
    }
    void update(const SessionSnapshot& s, const MotorInstance& m) {
        auto t = m.telemetry;
        bool fault = t && t->status >= 8;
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
DevicesView::DevicesView(CanopySession& session) : Gtk::Box(Gtk::Orientation::VERTICAL), session_(session) {
    auto& toolbar = box();
    toolbar.add_css_class("canopy-toolbar");
    add_.add_css_class("canopy-primary");
    toolbar.append(add_);
    auto& stop = box(6);
    stop.append(icon("estop"));
    stop.append(label("电机急停 (全部失能)"));
    estop_.set_child(stop);
    estop_.add_css_class("canopy-estop");
    estop_.set_tooltip_text("失能所有绑定电机并停止周期发送");
    estop_.set_hexpand(true);
    estop_.set_halign(Gtk::Align::END);
    estop_.signal_clicked().connect([this] {
        session_.trigger_estop();
        update(session_.snapshot());
    });
    toolbar.append(estop_);
    append(toolbar);

    auto& notice = box(8, Gtk::Orientation::VERTICAL);
    notice.add_css_class("canopy-banner-info");
    notice.set_margin(12);
    auto& heading = box();
    expand(message_);
    heading.append(message_);
    heading.append(all_);
    notice.append(heading);
    auto& strip = *Gtk::make_managed<Gtk::ScrolledWindow>();
    strip.set_policy(Gtk::PolicyType::AUTOMATIC, Gtk::PolicyType::NEVER);
    strip.set_child(quick_);
    notice.append(strip);
    discovery_.set_child(notice);
    append(discovery_);
    auto& form = box(9, Gtk::Orientation::VERTICAL);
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
    field("设备配置", *Gtk::make_managed<Gtk::DropDown>(std::vector<Glib::ustring>{"DM4310"}));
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
    binding_.set_child(form);
    binding_.set_parent(add_);
    add_.signal_toggled().connect([this] {
        if (add_.get_active()) {
            error_.hide();
            binding_.popup();
        } else
            binding_.popdown();
    });
    binding_.signal_closed().connect([this] { add_.set_active(false); });
    ok.signal_clicked().connect([this] {
        auto tx = parse_id(tx_.get_text().raw()), rx = parse_id(rx_.get_text().raw());
        if (tx && rx && session_.bind_motor(name_.get_text(), DeviceProfile::dm4310(), *tx, *rx))
            binding_.popdown();
        else {
            error_.set_text("请检查名称、标准帧 ID 或重复绑定");
            error_.show();
        }
    });
    all_.signal_clicked().connect([this] {
        for (auto [tx, rx] : unbound_)
            bind(tx, rx);
    });
    empty_.set_margin(40);
    empty_.add_css_class("canopy-muted");
    append(empty_);
    flow_.set_selection_mode(Gtk::SelectionMode::NONE);
    flow_.set_valign(Gtk::Align::START);
    flow_.set_margin(10);
    flow_.set_homogeneous(true);
    flow_.set_min_children_per_line(1);
    flow_.set_max_children_per_line(2);
    flow_.set_column_spacing(8);
    flow_.set_row_spacing(6);
    auto& scroll = *Gtk::make_managed<Gtk::ScrolledWindow>();
    scroll.set_vexpand(true);
    scroll.set_child(flow_);
    append(scroll);
}
DevicesView::~DevicesView() {
    binding_.unparent();
}
void DevicesView::prefill(const CanFrame& f) {
    bool feedback = looks_like_damiao_feedback(f);
    bool received = f.source == FrameSource::Rx;
    auto tx = feedback ? (f.data[0] & 15u) : received && f.id > 0x10 ? f.id - 0x10 : f.id;
    auto rx = received ? f.id : tx + 0x10;
    name_.set_text(default_name(tx));
    tx_.set_text(std::format("0x{:02X}", tx));
    rx_.set_text(std::format("0x{:02X}", rx));
    add_.set_active(true);
}
void DevicesView::bind(uint32_t tx, uint32_t rx) {
    session_.bind_motor(default_name(tx), DeviceProfile::dm4310(), tx, rx);
}
void DevicesView::update(const SessionSnapshot& s) {
    decltype(unbound_) next;
    if (s.connected)
        for (auto d : s.discovered_devices)
            if (std::ranges::none_of(
                    s.motors, [&](auto& m) { return m.tx_id == d.motor_id && m.rx_id == d.master_id; }))
                next.emplace_back(d.motor_id, d.master_id);
    if (next != unbound_) {
        unbound_ = std::move(next);
        while (auto* w = quick_.get_first_child())
            quick_.remove(*w);
        text(message_,
             std::format("被动发现 {} 台达妙电机（未发送探测帧，绑定后默认失能）", unbound_.size()));
        for (auto [tx, rx] : unbound_) {
            auto& b = *Gtk::make_managed<Gtk::Button>(
                std::format("绑定 DM4310 #{} (0x{:02X}/0x{:02X})", tx, tx, rx));
            b.signal_clicked().connect([this, tx, rx] { bind(tx, rx); });
            quick_.append(b);
        }
        discovery_.set_reveal_child(!unbound_.empty());
    }
    discovery_.set_sensitive(!upgrading(s));
    add_.set_sensitive(!upgrading(s));
    empty_.set_visible(s.motors.empty());
    estop_.set_sensitive(s.connected && s.channel_started);
    style(estop_, "canopy-estop-armed", std::ranges::any_of(s.motors, &MotorInstance::enabled));
    std::erase_if(cards_, [&](auto& pair) {
        if (std::ranges::find(s.motors, pair.first, &MotorInstance::instance_id) != s.motors.end())
            return false;
        flow_.remove(*pair.second->get_parent());
        return true;
    });
    for (auto& m : s.motors) {
        auto& card = cards_[m.instance_id];
        if (!card) {
            card = Gtk::make_managed<MotorCard>(session_, m);
            flow_.append(*card);
        }
        card->update(s, m);
    }
}
} // namespace canopy::ui
