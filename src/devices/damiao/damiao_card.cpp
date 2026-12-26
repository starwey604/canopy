#include "damiao_ui.h"
#include "canopy/ui/dual_track_slider.h"
#include "canopy/ui/mode_segmented_bar.h"
#include <gtkmm/stack.h>
namespace canopy::ui {
namespace {
using Mode = DamiaoControlMode;
class DamiaoMotorCard final : public DeviceCardBase {
    CanopySession& session_;
    uint64_t id_;
    Gtk::Label state_, reason_, fw_, sync_, binding_, metrics_, amps_;
    Gtk::ToggleButton enable_{"使能"};
    Gtk::Button zero_{"设零"}, clear_{"清错"}, remove_{"×"};
    ModeSegmentedBar modes_{"MIT", "位置速度", "速度", "力位混控"};
    DualTrackSlider slider_{SliderConfig{}};
    std::array<std::optional<std::pair<double, double>>, 4> custom_bounds_;
    Gtk::Stack params_;
    Gtk::SpinButton kp_, kd_, vel_, torque_, pv_, speed_, limit_, current_;
    Mode mode_{Mode::Mit};
    uint64_t epoch_{};
    bool armed_{}, updating_{}, online_{};
    double target_{};
    void command(DamiaoCommand c) { session_.send_device_command(id_, std::move(c)); }
    void send(double x) {
        if (!armed_ || updating_)
            return;
        target_ = x;
        switch (mode_) {
        case Mode::Mit:
            command(MotorTarget{x, vel_.get_value(), kp_.get_value(), kd_.get_value(), torque_.get_value()});
            break;
        case Mode::PosVel:
            command(DamiaoPosVelTarget{x, pv_.get_value()});
            break;
        case Mode::Vel:
            command(DamiaoVelTarget{x});
            break;
        case Mode::ForcePos:
            command(DamiaoForcePosTarget{x, limit_.get_value(), current_.get_value() / 100});
            break;
        }
    }
    void controls(const DamiaoState& m) {
        updating_ = true;
        mode_ = m.mode;
        auto& r = m.profile.soft_limits;
        int i = int(mode_) - 1;
        modes_.set_active_index(i);
        constexpr const char* pages[] = {"mit", "pos_vel", "vel", "force_pos"};
        params_.set_visible_child(pages[i]);
        params_.set_sensitive(armed_);
        auto sync = [](Gtk::SpinButton& b, double v, double lo, double hi) {
            if (editing(b))
                return;
            b.set_range(lo, hi);
            if (b.get_value() != v)
                b.set_value(v);
        };
        auto t = m.telemetry;
        SliderConfig cfg{r.p_min, r.p_max, .01, .5, 3, "rad", "目标位置"};
        switch (mode_) {
        case Mode::Mit:
            cfg.hard_min = r.p_min;
            cfg.hard_max = r.p_max;
            cfg.step = .001;
            cfg.page_step = .1;
            cfg.caption = "MIT 位置 · 软限位";
            target_ = m.target.p_des;
            sync(kp_, m.target.kp, r.kp_min, r.kp_max);
            sync(kd_, m.target.kd, r.kd_min, r.kd_max);
            sync(vel_, m.target.v_des, r.v_min, r.v_max);
            sync(torque_, m.target.t_ff, r.t_min, r.t_max);
            break;
        case Mode::PosVel:
            target_ = m.pos_vel_target.p_des;
            sync(pv_, m.pos_vel_target.v_des, 0, 1e6);
            break;
        case Mode::Vel: {
            double v = m.has_param(6) && m.param_float(6) > 0 ? double(m.param_float(6)) : r.v_max;
            cfg = {-v, v, .05, 1, 2, "rad/s", "目标速度"};
            target_ = m.vel_target.v_des;
            sync(speed_, target_, cfg.hard_min, cfg.hard_max);
            break;
        }
        case Mode::ForcePos:
            cfg.caption = "目标位置 (PVT)";
            target_ = m.force_pos_target.p_des;
            sync(limit_, m.force_pos_target.v_lim, 0, 100);
            sync(current_, m.force_pos_target.i_lim_pu * 100, 0, 100);
            text(amps_, m.has_param(59)
                            ? std::format("≈ {:.2f} A", m.param_float(59) * m.force_pos_target.i_lim_pu)
                            : "");
            break;
        }
        cfg.apply_window(custom_bounds_[i], target_);
        slider_.configure(cfg);
        slider_.update(target_, t ? std::optional(mode_ == Mode::Vel ? t->vel : t->pos) : std::nullopt,
                       armed_);
        updating_ = false;
    }

public:
    DamiaoMotorCard(CanopySession& session, const DeviceInstanceSnapshot& dev)
        : DeviceCardBase(Gtk::Orientation::VERTICAL, 7), session_(session), id_(dev.instance_id) {
        for (auto c : {"canopy-surface", "canopy-card", "canopy-motor-bar"})
            add_css_class(c);
        auto& header = box(8);
        header.add_css_class("canopy-motor-header");
        header.append(icon("motor", 20));
        auto& title = label(dev.name, "canopy-heading");
        title.set_tooltip_text(dev.name);
        expand(title);
        header.append(title);
        fw_.add_css_class("canopy-pill-wisp");
        sync_.add_css_class("canopy-pill-warn");
        binding_.add_css_class("canopy-id-chip");
        binding_.add_css_class("canopy-mono");
        reason_.add_css_class("canopy-banner-warn");
        expand(reason_);
        header.append(fw_);
        header.append(sync_);
        header.append(binding_);
        state_.add_css_class("canopy-motor-status");
        state_.set_valign(Gtk::Align::CENTER);
        enable_.set_valign(Gtk::Align::CENTER);
        header.append(state_);
        header.append(reason_);
        header.append(enable_);
        header.append(zero_);
        header.append(clear_);
        auto& detail = *Gtk::make_managed<Gtk::Button>("详情");
        detail.set_name("motor-detail");
        detail.signal_clicked().connect([this] { detail_requested.emit(); });
        header.append(detail);
        header.append(remove_);
        remove_.set_tooltip_text("移除电机");
        append(header);
        auto& row = box();
        row.append(modes_);
        expand(metrics_);
        metrics_.set_xalign(1);
        metrics_.add_css_class("canopy-metrics-strip");
        metrics_.add_css_class("canopy-mono");
        row.append(metrics_);
        append(row);
        append(slider_);
        auto page = [&](const char* key) -> Gtk::Box& {
            auto& b = box(12);
            params_.add(b, key);
            return b;
        };
        auto spin = [this](Gtk::Box& row, Gtk::SpinButton& b, const char* title, double lo, double hi,
                           double step, int digits) {
            auto& group = box(5);
            group.set_hexpand(true);
            group.append(label(title, "canopy-muted"));
            numeric(b, lo, hi, step, digits, 0);
            b.set_width_chars(5);
            b.signal_value_changed().connect([this, &b] { send(&b == &speed_ ? b.get_value() : target_); });
            group.append(b);
            row.append(group);
        };
        auto& mit = page("mit");
        spin(mit, kp_, "Kp", 0, 500, 1, 1);
        spin(mit, kd_, "Kd", 0, 5, .05, 2);
        spin(mit, vel_, "前馈速度 · rad/s", -30, 30, .1, 2);
        spin(mit, torque_, "前馈力矩 · N·m", -10, 10, .05, 2);
        spin(page("pos_vel"), pv_, "最大速度限幅 · rad/s", 0, 1e6, .5, 2);
        auto& vel = page("vel");
        spin(vel, speed_, "目标速度微调 · rad/s", -1e6, 1e6, .1, 2);
        auto& stop = *Gtk::make_managed<Gtk::Button>("急停归零 (v=0)");
        stop.signal_clicked().connect([this] { send(0); });
        vel.append(stop);
        auto& fp = page("force_pos");
        spin(fp, limit_, "速度限幅 · rad/s", 0, 100, .5, 2);
        spin(fp, current_, "电流限幅 · %FS", 0, 100, 1, 1);
        fp.append(amps_);
        params_.set_name("damiao-mode-params");
        params_.add_css_class("canopy-param-row");
        append(params_);
        modes_.selected.connect([this](int idx) {
            command(DamiaoSwitchMode{Mode(idx + 1)});
            modes_.set_active_index(int(mode_) - 1);
        });
        slider_.changed.connect([this](double x) { send(x); });
        slider_.bounds_changed.connect(
            [this](double lo, double hi) { custom_bounds_[int(mode_) - 1] = std::pair{lo, hi}; });
        enable_.signal_clicked().connect([this] { session_.set_device_enabled(id_, enable_.get_active()); });
        zero_.signal_clicked().connect([this] { command(DamiaoSetZero{}); });
        clear_.signal_clicked().connect([this] { command(DamiaoClearError{}); });
        remove_.signal_clicked().connect([this] { session_.unbind_device(id_); });
    }
    void update(const SessionSnapshot& s, const DeviceInstanceSnapshot& dev) override {
        auto& m = *std::static_pointer_cast<const DamiaoState>(dev.state);
        bool ready = can_send(s);
        bool starting = ready && (!online_ || epoch_ != m.connection_epoch) && !m.param_op.active &&
                        m.sync_state == DamiaoSyncState::Unsynced;
        if (starting)
            command(DamiaoSyncEssentials{});
        epoch_ = m.connection_epoch;
        online_ = ready;
        armed_ = ready && m.enabled && !dev.faulted;
        text(fw_, firmware(m));
        text(binding_, dev.binding_summary);
        sync_.set_visible(m.sync_state != DamiaoSyncState::Synced);
        text(sync_, m.sync_state == DamiaoSyncState::Syncing           ? "同步中"
                    : m.sync_state == DamiaoSyncState::TimeoutFallback ? "未同步 · 默认映射"
                                                                       : "未同步");
        bool online = s.connected && s.channel_started;
        text(state_, !online ? "离线" : dev.faulted ? "故障" : m.enabled ? "已使能" : "未使能");
        pill(state_, !online ? "idle" : dev.faulted ? "err" : m.enabled ? "ok" : "idle");
        enable_.set_active(m.enabled);
        auto action = m.enabled ? "失能" : "使能";
        if (enable_.get_label() != action)
            enable_.set_label(action);
        style(enable_, "canopy-primary", !m.enabled);
        enable_.set_sensitive(
            m.enabled || (ready && !dev.faulted && !m.mode_uncertain && !starting && !m.param_op.active));
        zero_.set_sensitive(ready && !dev.faulted && !m.mode_uncertain && !m.param_op.active);
        clear_.set_visible(dev.faulted);
        clear_.set_sensitive(ready);
        remove_.set_sensitive(!upgrading(s) && !m.enabled && !m.param_op.active);
        modes_.set_sensitive((ready || !s.connected) && !starting && !m.param_op.active);
        auto reason = m.disarmed_reason;
        if (reason.empty() && m.sync_state != DamiaoSyncState::TimeoutFallback)
            reason = m.param_op.last_error;
        if (reason.empty() && !m.control_period_us && m.has_param(9) && m.params[9].raw)
            reason = "通讯超时已启用，但未配置周期发送";
        if (m.mode_uncertain)
            reason = "模式未确认，请在详情中重新读取";
        reason_.set_visible(!reason.empty());
        text(reason_, reason);
        reason_.set_tooltip_text(reason);
        auto t = m.telemetry;
        auto line =
            t ? std::format("位置 {:+.3f} rad · 速度 {:+.2f} rad/s · 力矩 {:+.2f} N·m · 温度 {}/{} °C",
                            t->pos, t->vel, t->torque, t->t_mos, t->t_rotor)
              : "等待反馈";
        text(metrics_, line);
        metrics_.set_tooltip_text(line);
        controls(m);
    }
};
class DamiaoForm final : public DeviceBindForm {
    CanopySession& session_;
    Gtk::Entry name_, tx_, rx_;
    Gtk::Label preview_, error_;
    Gtk::Button ok_{"确认添加"};
    bool custom_{}, syncing_{};
    void validate() {
        auto x = motor_id(tx_.get_text().raw()), y = motor_id(rx_.get_text().raw());
        if (x && !custom_) {
            syncing_ = true;
            name_.set_text(std::format("达妙 #{}", *x));
            syncing_ = false;
        }
        auto err = x && y ? damiao_binding_error(session_.snapshot().devices, {*x, *y})
                          : "请输入十进制或 0x 开头的十六进制 ID";
        text(preview_, x && y && *x <= 0x4fe && *y <= 0x7fe
                           ? std::format("MIT 0x{:03X} · Pos-Vel 0x{:03X} · Vel 0x{:03X}\nPVT 0x{:03X} · RX "
                                         "0x{:03X} · Param 0x7FF",
                                         *x, *x + 256, *x + 512, *x + 768, *y)
                           : "");
        error_.set_visible(!err.empty());
        text(error_, err);
        ok_.set_sensitive(err.empty());
    }

public:
    DamiaoForm(CanopySession& session, std::function<void()> close)
        : DeviceBindForm(Gtk::Orientation::VERTICAL, 10), session_(session) {
        set_margin(10);
        auto field = [&](const char* title, Gtk::Entry& input) {
            auto& row = box();
            auto& l = label(title);
            l.set_size_request(144, -1);
            row.append(l);
            input.set_hexpand(true);
            row.append(input);
            append(row);
        };
        tx_.set_name("motor-tx");
        rx_.set_name("motor-rx");
        name_.set_name("motor-name");
        field("CAN ID (ESC_ID)", tx_);
        field("Master ID (MST_ID)", rx_);
        field("名称 (可选)", name_);
        tx_.set_text("0x01");
        rx_.set_text("0x00");
        preview_.add_css_class("canopy-mono");
        preview_.add_css_class("canopy-metrics-strip");
        error_.add_css_class("canopy-banner-warn");
        error_.set_wrap(true);
        ok_.add_css_class("canopy-primary");
        append(preview_);
        append(error_);
        append(ok_);
        tx_.signal_changed().connect([this] { validate(); });
        rx_.signal_changed().connect([this] { validate(); });
        name_.signal_changed().connect([this] {
            if (!syncing_)
                custom_ = true;
        });
        validate();
        ok_.signal_clicked().connect([this, close = std::move(close)] {
            validate();
            if (!ok_.get_sensitive())
                return;
            auto x = *motor_id(tx_.get_text().raw()), y = *motor_id(rx_.get_text().raw());
            auto name = name_.get_text().raw();
            if (name.empty())
                name = std::format("达妙 #{}", x);
            auto id = session_.bind_device("damiao", name,
                                           DamiaoBindConfig{DeviceProfile::damiao_default(), x, y, 1000});
            if (!id) {
                error_.set_text("无法绑定，请检查 ID 或名称");
                error_.show();
                return;
            }
            if (can_send(session_.snapshot()))
                session_.send_device_command(id, DamiaoCommand{DamiaoSyncEssentials{}});
            close();
        });
    }
    void focus_initial() override {
        tx_.grab_focus();
        tx_.select_region(0, -1);
    }
    bool prefill(const CanFrame& f) override {
        bool rx = f.source == FrameSource::Rx;
        auto esc = looks_like_damiao_feedback(f) ? f.data[0] & 15u
                   : rx                          ? (f.id > 16 && f.id <= 31 ? f.id - 16 : 1)
                                                 : f.id & 255;
        custom_ = false;
        tx_.set_text(std::format("0x{:02X}", esc));
        rx_.set_text(std::format("0x{:02X}", rx ? f.id : 0));
        validate();
        return true;
    }
};
} // namespace
class DamiaoUi final : public IDeviceUiPlugin {
public:
    std::string_view family_id() const noexcept override { return "damiao"; }
    DeviceBrandMeta brand_meta() const override {
        return {"damiao",
                "达妙 Damiao",
                "MIT · 位置速度 · 速度 · 力位混控",
                "CAN / CAN FD",
                "/org/wispcan/canopy/brands/damiao.png",
                "canopy-motor-symbolic",
                "DM",
                true};
    }
    DeviceBindForm* create_bind_form(CanopySession& s, std::function<void()> close) const override {
        return Gtk::make_managed<DamiaoForm>(s, std::move(close));
    }
    DeviceDetailPanelBase* create_detail_panel(CanopySession& s,
                                               const DeviceInstanceSnapshot& dev) const override {
        return make_damiao_detail(s, dev);
    }
    DeviceCardBase* create_card(CanopySession& s, const DeviceInstanceSnapshot& dev) const override {
        return Gtk::make_managed<DamiaoMotorCard>(s, dev);
    }
};
std::shared_ptr<const IDeviceUiPlugin> make_damiao_ui() {
    return std::make_shared<DamiaoUi>();
}
} // namespace canopy::ui
