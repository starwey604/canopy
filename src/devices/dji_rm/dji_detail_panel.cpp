#include "dji_ui.h"
#include "wire.h"
#include "../../ui/widgets.h"
#include <gtkmm/checkbutton.h>
#include <gtkmm/dropdown.h>
#include <gtkmm/expander.h>

namespace canopy::ui {
namespace {
using enum DjiModel;

// A field follows the worker until edited. Clean fields keep following even when
// another field in the same section is dirty (e.g. a gain changed on the card).
struct Field : Gtk::SpinButton {
    double baseline{};
    bool dirty() const { return get_value() != baseline; }
    void sync(double value, bool force) {
        if (force || (!dirty() && (get_state_flags() & Gtk::StateFlags::FOCUS_WITHIN) == Gtk::StateFlags{}))
            set_value(value);
        baseline = value;
    }
};
struct Section {
    Gtk::Box& body = box(7, Gtk::Orientation::VERTICAL);
    Gtk::Button apply;
    std::vector<Field*> fields;
    bool reload{true};
    void refresh(bool changed, bool ready, bool valid = true) {
        for (auto f : fields) {
            style(*f, "canopy-dirty", f->dirty());
            changed |= f->dirty();
        }
        style(apply, "canopy-primary", changed);
        apply.set_sensitive(changed && ready && valid);
    }
};
struct Loop {
    Field kp, ki, kd, integral, output, alpha;
    void sync(const DjiPidParams& p, bool force) {
        kp.sync(p.kp, force);
        ki.sync(p.ki, force);
        kd.sync(p.kd, force);
        integral.sync(p.integral_limit, force);
        output.sync(p.output_limit, force);
        alpha.sync(p.d_filter_alpha, force);
    }
    DjiPidParams read() const {
        return {kp.get_value(),       ki.get_value(),     kd.get_value(),
                integral.get_value(), output.get_value(), alpha.get_value()};
    }
};

class DjiDetailPanel final : public DeviceDetailPanelBase {
    CanopySession& session_;
    uint64_t id_;
    DjiState s_;
    DjiSpec spec_;
    bool syncing_{}, ready_{};
    Section mech_, pid_, mit_;
    Field gear_, kt_, lo_, hi_, limit_, amps_, torque_, watchdog_;
    Gtk::CheckButton custom_{"手动覆盖 Kt"}, soft_{"启用软位置限位"};
    Gtk::Label derived_, invalid_, peak_;
    Loop pos_, vel_;
    Gtk::Button reset_{"恢复默认参数"}, zero_{"设零"}, enable_{"使能"};
    Field kp_, kd_, tau_, r_, ke_, bus_;
    Gtk::Label angles_, temp_, error_, warnings_, feedback_;
    Gtk::Box tools_{Gtk::Orientation::VERTICAL, 6};
    Gtk::DropDown* choice_{};
    std::vector<uint8_t> codes_;
    std::shared_ptr<VirtualWispUsbDevice> virtual_;
    bool voltage() const { return dji::voltage(s_.config); }
    double max_output() const { return voltage() ? dji::voltage_raw : spec_.amps; }
    void section(Gtk::Box& body, const char* title) {
        body.add_css_class("canopy-detail-section");
        body.append(label(title, "canopy-heading"));
        append(body);
    }
    void field(Section& group, Field& f, const std::string& name, const char* caption, double low,
               double high, double step, int digits, Gtk::Box* parent = nullptr) {
        auto& row = box(5);
        auto& l = label(caption, "canopy-muted");
        l.set_hexpand(true);
        row.append(l);
        f.set_name(name);
        numeric(f, low, high, step, digits, low);
        f.set_width_chars(9);
        f.set_max_width_chars(11);
        f.signal_value_changed().connect([this] { validate(); });
        group.fields.push_back(&f);
        row.append(f);
        (parent ? *parent : group.body).append(row);
    }
    void apply(Section& section, DjiCommand cmd) {
        section.reload = session_.send_device_command(id_, std::move(cmd));
        text(feedback_, section.reload ? "" : "参数未应用，请检查范围或总线状态。");
        feedback_.set_visible(!section.reload);
        if (section.reload)
            section.apply.set_sensitive(false);
    }
    void validate() {
        if (syncing_)
            return;
        syncing_ = true;
        bool manual = custom_.get_active(), soft = soft_.get_active();
        kt_.set_sensitive(manual);
        lo_.set_sensitive(soft);
        hi_.set_sensitive(soft);
        double automatic = dji::automatic_kt(spec_, gear_.get_value());
        if (!manual)
            kt_.set_value(automatic);
        text(derived_, std::format("自动 Kt  {:.5f} × {:.4f} = {:.5f} N·m/A", spec_.kt_rotor,
                                   gear_.get_value(), automatic));
        bool valid = lo_.get_value() < hi_.get_value();
        invalid_.set_visible(!valid);
        style(custom_, "canopy-dirty", manual != s_.mech.custom_kt_enabled);
        style(soft_, "canopy-dirty", soft != s_.mech.soft_pos_limit_active);
        mech_.refresh(manual != s_.mech.custom_kt_enabled || soft != s_.mech.soft_pos_limit_active, ready_,
                      valid);
        pid_.refresh(false, ready_);
        mit_.refresh(false, ready_);
        syncing_ = false;
    }
    void mechanics() {
        auto& body = mech_.body;
        section(body, "电机与机械配置");
        auto slot = dji_slot(s_.config);
        body.append(
            label(std::format("{} · {}环 · ESC #{}", spec_.name, voltage() ? "电压" : "电流", s_.config.id),
                  "canopy-section"));
        body.append(label(
            std::format(
                "TX 0x{:03X} [{}] DATA[{}..{}] · RX 0x{:03X}\n{} Hz · 额定 {:.2f} N·m · 峰值 {:.3f} N·m",
                slot.can_id, slot.offset / 2, slot.offset, slot.offset + 1, dji_rx_id(s_.config),
                1000000 / s_.config.control_period_us, spec_.rated_torque, spec_.peak_torque),
            "canopy-small"));
        field(mech_, gear_, "dji-gear", "减速比", .01, 500, .5, 4);
        auto& factory = *Gtk::make_managed<Gtk::Button>("出厂");
        factory.signal_clicked().connect([this] { gear_.set_value(spec_.gear); });
        static_cast<Gtk::Box*>(gear_.get_parent())->append(factory);
        body.append(custom_);
        field(mech_, kt_, "dji-kt", "输出 Kt · N·m/A", .000001, 10000, .001, 6);
        derived_.add_css_class("canopy-muted");
        derived_.set_xalign(0);
        body.append(derived_);
        body.append(soft_);
        field(mech_, lo_, "dji-min", "下限 · rad", -1e5, 1e5, .1, 3);
        field(mech_, hi_, "dji-max", "上限 · rad", -1e5, 1e5, .1, 3);
        invalid_.set_text("下限必须小于上限");
        invalid_.add_css_class("canopy-banner-err");
        body.append(invalid_);
        field(mech_, limit_, "dji-limit", voltage() ? "电压限幅 · raw" : "安全输出 · A", 0, max_output(),
              voltage() ? 50 : .05, voltage() ? 0 : 2);
        field(mech_, amps_, "dji-amps", voltage() ? "MIT 限流 · A" : "电流上限 · A", 0, spec_.amps, .05, 3);
        field(mech_, torque_, "dji-torque", voltage() ? "MIT 力矩上限 · N·m" : "力矩上限 · N·m", 0, 10000,
              .01, 3);
        field(mech_, watchdog_, "dji-watchdog", "看门狗 · ms (0 关闭)", 0, 60000, 10, 0);
        custom_.signal_toggled().connect([this] { validate(); });
        soft_.signal_toggled().connect([this] { validate(); });
        mech_.apply.set_label("应用机械参数");
        mech_.apply.signal_clicked().connect([this] {
            apply(mech_, DjiMechConfig{gear_.get_value(), custom_.get_active(), kt_.get_value(),
                                       lo_.get_value(), hi_.get_value(), soft_.get_active(),
                                       limit_.get_value(), uint32_t(watchdog_.get_value_as_int()),
                                       amps_.get_value(), torque_.get_value()});
        });
        body.append(mech_.apply);
    }
    void loop(Loop& loop, bool position) {
        auto& exp = *Gtk::make_managed<Gtk::Expander>(position ? "位置环 · Position" : "速度环 · Velocity");
        auto& b = box(5, Gtk::Orientation::VERTICAL);
        exp.set_child(b);
        pid_.body.append(exp);
        std::string prefix = position ? "dji-pos-" : "dji-vel-";
        field(pid_, loop.kp, prefix + "kp", "Kp", 0, 1e6, .01, 4, &b);
        field(pid_, loop.ki, prefix + "ki", "Ki", 0, 1e6, .01, 4, &b);
        field(pid_, loop.kd, prefix + "kd", "Kd", 0, 1e6, .0001, 5, &b);
        field(pid_, loop.integral, prefix + "integral", "积分限幅", 0, 1e6, .1, 3, &b);
        field(pid_, loop.output, prefix + "output",
              position    ? "最大转速 · rad/s"
              : voltage() ? "输出限幅 · raw"
                          : "输出限幅 · A",
              0, position ? 1000 : max_output(), !position && voltage() ? 50 : .05,
              !position && voltage() ? 0 : 2, &b);
        field(pid_, loop.alpha, prefix + "alpha", "微分滤波 α", .005, 1, .005, 4, &b);
    }
    void tuning() {
        section(pid_.body, "OnePID 进阶调参");
        loop(pos_, true);
        loop(vel_, false);
        auto& actions = box();
        reset_.signal_clicked().connect([this] { apply(pid_, DjiResetDefaults{}); });
        actions.append(reset_);
        pid_.apply.set_label("应用 PID");
        pid_.apply.set_hexpand(true);
        pid_.apply.signal_clicked().connect([this] {
            auto v = vel_.read();
            apply(pid_, DjiFullTuning{pos_.read(), v, v.output_limit});
        });
        actions.append(pid_.apply);
        pid_.body.append(actions);
        section(mit_.body, "MIT 力位混控配置");
        field(mit_, kp_, "dji-kp-max", "Kp 上限 · N·m/rad", 0, 1e5, .1, 2);
        field(mit_, kd_, "dji-kd-max", "Kd 上限 · N·m·s/rad", 0, 1e5, .01, 3);
        field(mit_, tau_, "dji-mit-limit", "MIT 力矩限幅 · N·m", 0, 10000, .01, 3);
        peak_.set_xalign(0);
        peak_.add_css_class("canopy-muted");
        mit_.body.append(peak_);
        if (voltage()) {
            field(mit_, r_, "dji-r", "相电阻 R · Ω", .001, 1000, .01, 4);
            field(mit_, ke_, "dji-ke", "Ke · V/(rad/s)", 0, 1000, .001, 5);
            field(mit_, bus_, "dji-bus", "母线电压 · V", .01, 1000, .1, 2);
        }
        mit_.apply.set_label("应用 MIT 配置");
        mit_.apply.signal_clicked().connect([this] {
            auto c = s_.mit_config;
            c.kp_max = kp_.get_value();
            c.kd_max = kd_.get_value();
            c.torque_limit = tau_.get_value();
            if (voltage()) {
                c.r_phase = r_.get_value();
                c.ke_rotor = ke_.get_value();
                c.v_bus = bus_.get_value();
            }
            apply(mit_, c);
        });
        mit_.body.append(mit_.apply);
    }
    void diagnostics() {
        auto& b = box(7, Gtk::Orientation::VERTICAL);
        section(b, "实时诊断与控制");
        angles_.set_xalign(0);
        angles_.add_css_class("canopy-mono");
        angles_.set_wrap(true);
        b.append(angles_);
        b.append(temp_);
        b.append(error_);
        auto& row = box();
        zero_.set_hexpand(true);
        enable_.set_hexpand(true);
        zero_.signal_clicked().connect(
            [this] { session_.send_device_command(id_, DjiCommand{DjiSetZero{}}); });
        enable_.signal_clicked().connect(
            [this] { session_.set_device_enabled(id_, enable_.get_label() == "使能"); });
        row.append(zero_);
        row.append(enable_);
        b.append(row);
        auto m = s_.config.model;
        std::vector<Glib::ustring> labels;
        if (m == GM6020)
            labels = {"电流环", "电压环"};
        else {
            codes_ = m == C610_M2006 ? std::vector<uint8_t>{0, 2, 3, 4, 6, 7}
                                     : std::vector<uint8_t>{0, 1, 2, 3, 4, 5, 7, 8};
            for (auto code : codes_)
                labels.emplace_back(std::format("0x{:02X} · {}", code, dji_error(m, code)));
        }
        tools_.append(label(m == GM6020 ? "GM6020 虚拟模式" : "虚拟总线 · 故障注入", "canopy-section"));
        choice_ = Gtk::make_managed<Gtk::DropDown>(labels);
        choice_->set_selected(m == GM6020 ? 0 : codes_.size() - 1);
        tools_.append(*choice_);
        auto& actions = box();
        auto& run = *Gtk::make_managed<Gtk::Button>(m == GM6020 ? "切换虚拟模式" : "注入");
        run.set_hexpand(true);
        run.signal_clicked().connect([this, m] {
            if (!virtual_)
                return;
            auto idx = choice_->get_selected();
            bool ok = m == GM6020 ? virtual_->set_dji_gm6020_mode(s_.config.id, DjiDriveMode(idx))
                                  : virtual_->inject_dji_fault(dji_rx_id(s_.config), codes_.at(idx));
            text(feedback_, ok ? "" : "未找到对应的虚拟电机。");
            feedback_.set_visible(!ok);
        });
        actions.append(run);
        if (m != GM6020) {
            auto& clear = *Gtk::make_managed<Gtk::Button>("清除");
            clear.set_hexpand(true);
            clear.signal_clicked().connect([this] {
                if (virtual_)
                    virtual_->inject_dji_fault(dji_rx_id(s_.config), 0);
            });
            actions.append(clear);
        }
        tools_.append(actions);
        auto& fast = *Gtk::make_managed<Gtk::Button>("虚拟总线反馈切换至 1 kHz");
        fast.signal_clicked().connect([this, &fast] {
            if (virtual_) {
                virtual_->set_telemetry_hz(1000);
                fast.set_label("已设置虚拟总线反馈 · 1 kHz");
            }
        });
        tools_.append(fast);
        if (m == GM6020)
            tools_.append(warnings_);
        b.append(tools_);
    }
    void sync_fields(const DjiState& state) {
        syncing_ = true;
        auto& m = state.mech;
        bool force = mech_.reload;
        if (force || custom_.get_active() == s_.mech.custom_kt_enabled)
            custom_.set_active(m.custom_kt_enabled);
        if (force || soft_.get_active() == s_.mech.soft_pos_limit_active)
            soft_.set_active(m.soft_pos_limit_active);
        s_ = state;
        gear_.sync(m.gear_ratio, force);
        kt_.sync(m.kt_effective, force);
        lo_.sync(m.pos_limit_min, force);
        hi_.sync(m.pos_limit_max, force);
        limit_.sync(m.soft_output_limit, force);
        amps_.sync(m.current_limit_a, force);
        torque_.sync(m.torque_limit_nm, force);
        watchdog_.sync(m.watchdog_ms, force);
        pos_.sync(state.full_tuning.pos, pid_.reload);
        vel_.sync(state.full_tuning.vel, pid_.reload);
        auto& c = state.mit_config;
        kp_.sync(c.kp_max, mit_.reload);
        kd_.sync(c.kd_max, mit_.reload);
        tau_.sync(c.torque_limit, mit_.reload);
        if (voltage()) {
            r_.sync(c.r_phase, mit_.reload);
            ke_.sync(c.ke_rotor, mit_.reload);
            bus_.sync(c.v_bus, mit_.reload);
        }
        mech_.reload = pid_.reload = mit_.reload = false;
        syncing_ = false;
        validate();
    }

public:
    DjiDetailPanel(CanopySession& session, const DeviceInstanceSnapshot& dev)
        : DeviceDetailPanelBase(Gtk::Orientation::VERTICAL, 10), session_(session), id_(dev.instance_id),
          s_(*std::static_pointer_cast<const DjiState>(dev.state)), spec_(dji_spec(s_.config.model)) {
        set_margin(12);
        set_valign(Gtk::Align::START);
        add_css_class("canopy-dji");
        feedback_.add_css_class("canopy-banner-err");
        feedback_.hide();
        append(feedback_);
        mechanics();
        tuning();
        diagnostics();
    }
    void update(const SessionSnapshot& snap, const DeviceInstanceSnapshot& dev) override {
        ready_ = can_send(snap);
        sync_fields(*std::static_pointer_cast<const DjiState>(dev.state));
        auto& s = s_;
        auto m = s.config.model;
        text(peak_, std::format("当前减速比下理论峰值 {:.3f} N·m", spec_.amps * s.mech.kt_effective));
        reset_.set_sensitive(ready_);
        zero_.set_sensitive(ready_ && s.measured && !dev.faulted);
        enable_.set_label(dev.enabled ? "失能" : "使能");
        enable_.set_sensitive(dev.enabled || (ready_ && !dev.faulted));
        text(angles_,
             s.measured
                 ? std::format(
                       "编码器  {} / 8191  ({:.2f}°)\n累计  {:+} rev · {:+} rpm\n转子  {:+.3f} rad · {:+.2f} "
                       "rad/s\n输出  {:+.3f} rad · {:+.2f} rad/s\n电流  {:+.2f} A · {:+.3f} N·m",
                       s.raw_angle, s.raw_angle * 360. / 8192, s.revolutions, s.rpm, s.rotor_position,
                       s.rotor_velocity, s.position, s.velocity, s.current, s.torque)
                 : "等待反馈");
        bool sensor = m != C610_M2006 && s.measured;
        text(temp_, m == C610_M2006 ? "— (无温度传感器)"
                    : sensor        ? std::format("温度 {} °C", s.temperature)
                                    : "温度 —");
        pill(temp_, !sensor                                      ? "idle"
                    : s.temperature >= (m == GM6020 ? 126 : 125) ? "err"
                    : s.temperature >= (m == GM6020 ? 101 : 100) ? "warn"
                                                                 : "ok");
        text(error_, m == GM6020  ? "— (GM6020 无故障码字节)"
                     : s.measured ? std::format("DATA[7]  0x{:02X} · {}", s.error, dji_error(m, s.error))
                                  : "DATA[7] —");
        pill(error_, dev.faulted ? "err" : "idle");
        auto k = snap.adapter.kind;
        bool simulated =
            snap.connected && (k == BackendKind::VirtualWispCanFd || k == BackendKind::VirtualGenericGsUsb);
        virtual_ = simulated ? session_.virtual_device(snap.adapter.id) : nullptr;
        tools_.set_visible(bool(virtual_));
        if (virtual_ && m == GM6020)
            text(warnings_, std::format("电压误发警告：{}", virtual_->dji_voltage_warnings()));
    }
};
} // namespace
DeviceDetailPanelBase* make_dji_detail_panel(CanopySession& s, const DeviceInstanceSnapshot& d) {
    return Gtk::make_managed<DjiDetailPanel>(s, d);
}
} // namespace canopy::ui
