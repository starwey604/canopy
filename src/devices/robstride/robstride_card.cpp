#include "robstride_ui.h"
#include "canopy/ui/dual_track_slider.h"
#include "canopy/ui/mode_segmented_bar.h"
#include <glibmm/main.h>
#include <gtkmm/dropdown.h>
#include <gtkmm/expander.h>
#include <gtkmm/sizegroup.h>
#include <cmath>
#include <map>
#include <numbers>

namespace canopy::ui {
namespace {
using Mode = RobStrideControlMode;
constexpr double turn = 2 * std::numbers::pi;
constexpr auto vertical = Gtk::Orientation::VERTICAL;

std::vector<Glib::ustring> models() {
    std::vector<Glib::ustring> names;
    for (size_t i = 0; i < size_t(RobStrideModel::CyberGear); ++i)
        names.emplace_back(std::string(rs::presets[i].name));
    names.front() += " (EduLite 05 · ±6 N·m)";
    return names;
}

class RobStrideBindForm final : public DeviceBindForm {
    CanopySession& session_;
    bool cybergear_{};
    Gtk::Entry name_;
    Gtk::DropDown model_{models()};
    Gtk::SpinButton motor_, host_;
    Gtk::Label motor_hex_, host_hex_, progress_, error_;
    Gtk::Button scan_{"扫描在线电机 (0x7F, 1~16)"}, bind_{"绑定电机"};
    Gtk::Box results_{vertical, 4};
    Gtk::DropDown frequency_{
        std::vector<Glib::ustring>{"100 Hz (10 ms)", "200 Hz (5 ms)", "500 Hz (2 ms)", "1000 Hz (1 ms)"}};
    robstride::LimitsEditor limits_;
    sigc::connection timer_, refresh_;
    uint64_t epoch_{}, sequence_{};
    int rounds_{};
    std::map<uint32_t, uint64_t> baseline_;
    std::map<uint8_t, std::string> found_;

    RobStrideBindConfig config() const {
        constexpr uint32_t periods[]{10000, 5000, 2000, 1000};
        return {uint8_t(motor_.get_value_as_int()),
                uint8_t(host_.get_value_as_int()),
                cybergear_ ? RobStrideModel::CyberGear : RobStrideModel(model_.get_selected()),
                {periods[frequency_.get_selected()], limits_.value()}};
    }
    void validate() {
        auto c = config();
        auto placeholder = cybergear_ ? std::format("小米 CyberGear #{}", c.motor_id)
                                      : std::format("灵足 {} #{}", rs::preset(c.model).name, c.motor_id);
        if (name_.get_placeholder_text().raw() != placeholder)
            name_.set_placeholder_text(placeholder);
        text(motor_hex_, std::format("0x{:02X}", c.motor_id));
        text(host_hex_, std::format("0x{:02X}", c.host_id));
        auto s = session_.snapshot();
        auto msg = robstride_binding_error(s.devices, c);
        text(error_, msg);
        error_.set_visible(!msg.empty());
        scan_.set_sensitive(!rounds_ && can_send(s));
        bind_.set_sensitive(msg.empty());
    }
    static bool reply(const CanFrame& f) {
        return f.source == FrameSource::Rx && rs::valid_frame(f) && rs::comm(f) == rs::Comm::GetDeviceId &&
               rs::target(f) == 0xfe && rs::sender(f) && rs::sender(f) <= 253;
    }
    void collect(const CanFrame& f) {
        if (reply(f))
            found_[rs::sender(f)] = robstride::uid(std::span(f.data).first<8>());
    }
    bool poll() {
        auto snap = session_.snapshot();
        if (!can_send(snap) || snap.capture_epoch != epoch_) {
            rounds_ = 0;
            text(progress_, "扫描已中止");
            validate();
            return false;
        }
        for (auto& r : snap.rows)
            if (reply(r.latest) && r.count > baseline_[r.key.id])
                collect(r.latest);
        for (auto& f : session_.trace_since(sequence_, snap))
            collect(f);
        sequence_ = snap.trace_sequence;
        if (--rounds_)
            return true;
        text(progress_, found_.empty() ? "未发现电机" : (cybergear_ ? "选择扫描到的节点 ID" : "选择 ID 并确认型号"));
        for (auto& [id, uid] : found_) {
            auto& chip = *Gtk::make_managed<Gtk::Button>(std::format("#{} (0x{:02X}) · UID {}", id, id, uid));
            chip.add_css_class("canopy-rs-node");
            chip.signal_clicked().connect([this, id] {
                motor_.set_value(id);
                validate();
            });
            results_.append(chip);
        }
        validate();
        return false;
    }
    void scan() {
        host_.update();
        auto s = session_.snapshot();
        if (rounds_ || !can_send(s))
            return validate();
        found_.clear();
        baseline_.clear();
        while (auto* w = results_.get_first_child())
            results_.remove(*w);
        epoch_ = s.capture_epoch;
        sequence_ = s.trace_sequence;
        for (auto& r : s.rows)
            if (reply(r.latest))
                baseline_[r.key.id] = r.count;
        auto host = config().host_id;
        for (int i = 0; i <= 16; ++i) {
            if (!session_.send_frame(rs::request(rs::Comm::GetDeviceId, host, i ? i : 0x7f))) {
                text(progress_, "发送失败");
                return validate();
            }
        }
        scan_.set_sensitive(false);
        text(progress_, "扫描中…");
        rounds_ = 6;
        timer_ = Glib::signal_timeout().connect(sigc::mem_fun(*this, &RobStrideBindForm::poll), 60);
    }
    void stop_timers() {
        refresh_.disconnect();
        timer_.disconnect();
        if (rounds_) {
            rounds_ = 0;
            text(progress_, "扫描已中止");
        }
    }

public:
    RobStrideBindForm(CanopySession& s, std::function<void()> close, bool cybergear = false)
        : DeviceBindForm(vertical, 8), session_(s), cybergear_(cybergear),
          limits_(RobStrideBindConfig{.model = cybergear ? RobStrideModel::CyberGear : RobStrideModel::EL05}) {
        set_margin(12);
        auto field = [](Gtk::Box& body, const char* title, Gtk::Widget& w, Gtk::Label* hint = nullptr) {
            auto& row = box();
            auto& caption = label(title, "canopy-muted");
            caption.set_size_request(84, -1);
            row.append(caption);
            w.set_hexpand(true);
            row.append(w);
            if (hint) {
                hint->add_css_class("canopy-mono");
                row.append(*hint);
            }
            body.append(row);
        };
        name_.set_name("motor-name");
        model_.set_name("robstride-model");
        motor_.set_name(cybergear_ ? "cybergear-id" : "robstride-id");
        host_.set_name(cybergear_ ? "cybergear-host" : "robstride-host");
        numeric(motor_, 1, 253, 1, 0, 127);
        numeric(host_, 0, 253, 1, 0, 253);
        field(*this, "名称", name_);
        if (cybergear_) {
            auto& spec = label("CyberGear · 7.75:1 · ±12 N·m · ±30 rad/s", "canopy-mono");
            spec.set_xalign(0);
            field(*this, "电机规格", spec);
        } else {
            field(*this, "电机型号", model_);
        }
        field(*this, "电机 ID", motor_, &motor_hex_);
        field(*this, "主机 ID", host_, &host_hex_);
        auto& row = box();
        row.append(scan_);
        progress_.add_css_class("canopy-muted");
        row.append(progress_);
        append(row);
        append(results_);
        auto& advanced = *Gtk::make_managed<Gtk::Expander>("高级选项");
        auto& body = box(7, vertical);
        body.set_margin_top(8);
        frequency_.set_selected(1);
        field(body, "控制频率", frequency_);
        body.append(limits_);
        advanced.set_child(body);
        append(advanced);
        error_.add_css_class("canopy-error-text");
        error_.set_wrap(true);
        append(error_);
        bind_.add_css_class("canopy-primary");
        append(bind_);

        auto refresh = sigc::mem_fun(*this, &RobStrideBindForm::validate);
        motor_.signal_value_changed().connect(refresh);
        host_.signal_value_changed().connect(refresh);
        frequency_.property_selected().signal_changed().connect(refresh);
        limits_.on_change(refresh);
        if (!cybergear_) {
            model_.property_selected().signal_changed().connect([this] {
                limits_.set_model(RobStrideModel(model_.get_selected()));
                validate();
            });
        }
        scan_.signal_clicked().connect(sigc::mem_fun(*this, &RobStrideBindForm::scan));
        signal_unmap().connect(sigc::mem_fun(*this, &RobStrideBindForm::stop_timers));
        signal_map().connect([this] {
            validate();
            refresh_ = Glib::signal_timeout().connect(
                [this] {
                    validate();
                    return true;
                },
                400);
        });
        bind_.signal_clicked().connect([this, close = std::move(close)] {
            motor_.update();
            host_.update();
            validate();
            if (!bind_.get_sensitive())
                return;
            auto name = name_.get_text();
            if (name.empty())
                name = name_.get_placeholder_text();
            if (session_.bind_device(cybergear_ ? "cybergear" : "robstride", name.raw(), config()))
                close();
            else {
                text(error_, "无法绑定，请检查 ID 和总线状态");
                error_.show();
            }
        });
        validate();
    }
    ~RobStrideBindForm() override { stop_timers(); }
    void focus_initial() override {
        motor_.grab_focus();
        motor_.select_region(0, -1);
    }
    bool prefill(const CanFrame& f) override {
        if (!rs::valid_frame(f) || !rs::sender(f) || rs::sender(f) > 253)
            return false;
        if (rs::comm(f) == rs::Comm::GetDeviceId) {
            if (rs::target(f) != 0xfe)
                return false;
            if (rs::sender(f) == host_.get_value_as_int())
                host_.set_value(252);
        } else if ((rs::comm(f) == rs::Comm::Feedback || rs::comm(f) == rs::Comm::ActiveReport) &&
                   !rs::is_report_request(f) && rs::valid_ids(rs::sender(f), rs::target(f)))
            host_.set_value(rs::target(f));
        else
            return false;
        motor_.set_value(rs::sender(f));
        validate();
        return true;
    }
};

class RobStrideCard final : public DeviceCardBase {
    static constexpr std::array rs_modes{Mode::Motion, Mode::Current, Mode::Velocity, Mode::PositionCSP,
                                         Mode::PositionPP};
    static constexpr std::array cg_modes{Mode::Motion, Mode::Current, Mode::Velocity, Mode::PositionPP};
    CanopySession& session_;
    uint64_t id_;
    bool cybergear_{};
    Gtk::Label firmware_, binding_, report_{"主动上报"}, state_, fault_, metrics_;
    Gtk::ToggleButton enable_{"使能"};
    Gtk::Button zero_{"设零"}, remove_{"×"}, clear_{"清除故障"};
    Glib::RefPtr<Gtk::SizeGroup> heights_{Gtk::SizeGroup::create(Gtk::SizeGroup::Mode::VERTICAL)};
    Gtk::Box alert_, controls_{Gtk::Orientation::HORIZONTAL, 8};
    ModeSegmentedBar bar_;
    DualTrackSlider slider_{SliderConfig{}};
    std::array<Gtk::SpinButton, 5> inputs_;
    std::array<Gtk::Label, 5> captions_;
    std::array<std::optional<std::pair<double, double>>, 5> bounds_;
    std::optional<double> center_;
    size_t index_{};
    bool active_{}, syncing_{};

    std::span<const Mode> modes() const noexcept {
        if (cybergear_)
            return cg_modes;
        return rs_modes;
    }
    void send(RobStrideCommand cmd) { session_.send_device_command(id_, std::move(cmd)); }
    void target() {
        if (!active_ || syncing_)
            return;
        auto value = [&](int i) { return inputs_[i].get_value(); };
        double x = value(0);
        switch (modes()[index_]) {
        case Mode::Motion: send(RobStrideMotion{x, value(3), value(1), value(2), value(4)}); break;
        case Mode::Current: send(RobStrideCurrent{x}); break;
        case Mode::Velocity: send(RobStrideVelocity{x, value(1), cybergear_ ? 0. : value(2)}); break;
        case Mode::PositionCSP: send(RobStrideCSP{x, value(1)}); break;
        case Mode::PositionPP:
            if (cybergear_)
                send(RobStrideCSP{x, value(1)});
            else
                send(RobStridePP{x, value(1), value(2), value(3)});
            break;
        }
    }
    void controls(const RobStrideState& m) {
        syncing_ = true;
        auto list = modes();
        auto it = std::ranges::find(list, m.mode);
        auto next = it == list.end() ? size_t{} : size_t(it - list.begin());
        bool changed = index_ != next;
        index_ = next;
        bar_.set_active_index(int(index_));
        controls_.set_sensitive(active_);
        auto l = m.binding.limits();
        auto field = [&](size_t i, const char* caption, double lo, double hi, double v, double step = .1,
                         int digits = 2) {
            text(captions_[i], caption);
            auto& spin = inputs_[i];
            if (changed || !robstride::editing(spin))
                numeric(spin, lo, hi, step, digits, v);
        };
        SliderConfig cfg;
        std::optional<double> measured;
        bool valid = m.anchored || m.synced;
        double x{};
        size_t count = 1;
        if (changed || !valid)
            center_.reset();
        switch (m.mode) {
        case Mode::Motion:
            cfg = {-l.p_max, l.p_max, .001, .1, 3, "rad", "目标位置", true, true, -l.p_max, l.p_max};
            x = std::remainder(m.motion.p_des, 2 * l.p_max);
            if (valid)
                measured = std::remainder(m.position, 2 * l.p_max);
            field(1, "Kp", 0, l.kp_max, m.motion.kp);
            field(2, "Kd", 0, l.kd_max, m.motion.kd, .01, 3);
            field(3, "速度 (rad/s)", -l.v_max, l.v_max, m.motion.v_des);
            field(4, "前馈转矩 (N·m)", -l.t_max, l.t_max, m.motion.t_ff, .01, 3);
            count = 5;
            break;
        case Mode::Current:
            cfg = {-l.i_max, l.i_max, .01, .5, 3, "A", "目标电流", true, true, -l.i_max, l.i_max};
            x = m.current.iq_ref;
            if (m.params[0x1a])
                measured = m.iq;
            break;
        case Mode::Velocity:
            cfg = {-l.v_max, l.v_max, .05, 1, 2, "rad/s", "目标速度", true, true, -l.v_max, l.v_max};
            x = m.velocity_target.v_des;
            if (valid)
                measured = m.velocity;
            field(1, "电流上限 (A)", 0, l.i_max, m.velocity_target.limit_cur);
            if (!cybergear_) {
                field(2, "加速度 (rad/s²)", 0, 1000, m.velocity_target.acc_rad);
                count = 3;
            } else {
                count = 2;
            }
            break;
        case Mode::PositionCSP:
        case Mode::PositionPP:
            if (valid)
                measured = m.position;
            // Freeze the window during a drag, even as the measured position changes.
            if (!center_ || !active_)
                center_ = measured;
            cfg = center_ ? SliderConfig{*center_ - turn, *center_ + turn} : SliderConfig{-12.57, 12.57};
            cfg.caption = "目标位置";
            if (cybergear_ || m.mode == Mode::PositionCSP) {
                x = !active_ && valid ? m.position : m.csp.p_des;
                field(1, "速度上限 (rad/s)", 0, l.v_max, m.csp.limit_spd);
                count = 2;
            } else {
                x = !active_ && valid ? m.position : m.pp.p_des;
                field(1, "最大速度 (rad/s)", 0, l.v_max, m.pp.vel_max);
                field(2, "加速度 (rad/s²)", 0, 1000, m.pp.acc_set);
                field(3, "减速度 (rad/s²)", 0, 1000, m.pp.dcc_set);
                count = 4;
            }
            break;
        }
        field(0,
              m.mode == Mode::Current    ? "目标电流 (A)"
              : m.mode == Mode::Velocity ? "目标速度 (rad/s)"
                                         : "目标位置 (rad)",
              cfg.hard_min, cfg.hard_max, x, cfg.step, cfg.precision);
        bool dcc_unsupported = !cybergear_ && m.mode == Mode::PositionPP && m.synced && !m.params[0x2e];
        inputs_[3].set_sensitive(!dcc_unsupported);
        inputs_[3].set_tooltip_text(dcc_unsupported ? "当前固件不支持独立减速度 (0x702E)" : "");
        for (size_t i = 1; i < inputs_.size(); ++i)
            inputs_[i].get_parent()->set_visible(i < count);
        cfg.apply_window(bounds_[index_], x);
        slider_.configure(cfg);
        slider_.update(x, measured, active_);
        syncing_ = false;
    }

public:
    RobStrideCard(CanopySession& s, const DeviceInstanceSnapshot& dev)
        : DeviceCardBase(vertical, 6), session_(s), id_(dev.instance_id),
          cybergear_(dev.family_id == "cybergear" ||
                     rs::is_cybergear(std::static_pointer_cast<const RobStrideState>(dev.state)->binding.model)),
          bar_(cybergear_ ? std::initializer_list<std::string_view>{"运控 MIT", "电流", "速度", "位置"}
                          : std::initializer_list<std::string_view>{"运控 MIT", "电流", "速度", "位置 CSP",
                                                                    "位置 PP"}) {
        for (auto css : {"canopy-surface", "canopy-card", "canopy-motor-bar"})
            add_css_class(css);
        auto& head = box(7);
        head.add_css_class("canopy-motor-header");
        head.append(icon("motor", 20));
        auto& title = label(dev.name, "canopy-heading");
        expand(title);
        title.set_tooltip_text(dev.name);
        head.append(title);
        auto& model = label(dev.model, "canopy-pill-wisp");
        firmware_.add_css_class("canopy-pill-idle");
        binding_.add_css_class("canopy-id-chip");
        binding_.add_css_class("canopy-mono");
        report_.add_css_class("canopy-pill-ok");
        for (auto w : {&model, &firmware_, &binding_, &report_}) {
            w->set_valign(Gtk::Align::CENTER);
            head.append(*w);
        }
        state_.add_css_class("canopy-motor-status");
        auto& detail = *Gtk::make_managed<Gtk::Button>("详情");
        detail.set_name("motor-detail");
        remove_.set_tooltip_text("移除电机");
        for (auto w : std::initializer_list<Gtk::Widget*>{&state_, &enable_, &zero_, &detail, &remove_}) {
            heights_->add_widget(*w);
            w->set_valign(Gtk::Align::CENTER);
            head.append(*w);
        }
        append(head);
        enable_.signal_clicked().connect([this] { session_.set_device_enabled(id_, enable_.get_active()); });
        zero_.signal_clicked().connect([this] { send(RobStrideSetZero{}); });
        detail.signal_clicked().connect([this] { detail_requested.emit(); });
        remove_.signal_clicked().connect([this] { session_.unbind_device(id_); });
        clear_.signal_clicked().connect([this] { send(RobStrideClearFaults{}); });
        alert_.add_css_class("canopy-banner-err");
        fault_.set_hexpand(true);
        fault_.set_xalign(0);
        fault_.set_wrap(true);
        alert_.append(fault_);
        alert_.append(clear_);
        append(alert_);
        metrics_.add_css_class("canopy-mono");
        metrics_.add_css_class("canopy-metrics-strip");
        metrics_.set_xalign(0);
        metrics_.set_wrap(true);
        append(metrics_);
        bar_.set_halign(Gtk::Align::START);
        bar_.selected.connect([this](int i) {
            active_ = false;
            send(modes()[size_t(i)]);
        });
        append(bar_);
        slider_.changed.connect([this](double x) {
            if (active_ && !syncing_)
                inputs_[0].set_value(x);
        });
        slider_.bounds_changed.connect([this](double a, double b) { bounds_[index_] = std::pair{a, b}; });
        append(slider_);
        controls_.add_css_class("canopy-param-row");
        for (size_t i = 0; i < inputs_.size(); ++i) {
            auto& group = box(5);
            captions_[i].add_css_class("canopy-muted");
            group.append(captions_[i]);
            auto& spin = inputs_[i];
            spin.set_width_chars(6);
            spin.set_max_width_chars(8);
            spin.signal_value_changed().connect(sigc::mem_fun(*this, &RobStrideCard::target));
            group.append(spin);
            controls_.append(group);
        }
        append(controls_);
    }
    void update(const SessionSnapshot& s, const DeviceInstanceSnapshot& dev) override {
        auto& m = *std::static_pointer_cast<const RobStrideState>(dev.state);
        bool online = s.connected && s.channel_started;
        bool idle = can_send(s) && !m.pending;
        bool syncing = m.pending > 0;
        bool unsynced = !syncing && !m.synced;
        active_ = can_send(s) && m.enabled && !m.faulted;
        text(firmware_, "FW " + m.fw_version);
        firmware_.set_visible(!cybergear_ && !m.fw_version.empty());
        text(binding_, dev.binding_summary);
        report_.set_visible(!cybergear_ && m.active_report);
        text(state_, !online     ? "离线"
                     : m.faulted ? "故障"
                     : syncing   ? "同步中"
                     : unsynced  ? (m.last_status == RobStrideStatus::Timeout  ? "同步超时"
                                    : m.last_status == RobStrideStatus::Failed ? "同步失败"
                                                                               : "未同步")
                     : m.enabled ? "已使能"
                                 : "未使能");
        pill(state_, !online                                                            ? "idle"
                     : m.faulted || (unsynced && m.last_status != RobStrideStatus::Ok) ? "err"
                     : syncing || unsynced                                             ? "warn"
                     : m.enabled                                                       ? "ok"
                                                                                       : "idle");
        enable_.set_active(m.enabled);
        auto action = m.enabled ? "失能" : "使能";
        if (enable_.get_label() != action)
            enable_.set_label(action);
        style(enable_, "canopy-primary", !m.enabled);
        enable_.set_sensitive(m.enabled || (idle && m.synced && !m.faulted));
        robstride::update_zero(zero_, m, idle, cybergear_);
        remove_.set_sensitive(!upgrading(s) && !m.enabled && !m.pending);
        alert_.set_visible(m.faulted);
        text(fault_, "故障：" + m.fault_text);
        clear_.set_sensitive(idle && !m.enabled);
        bar_.set_sensitive(idle || !s.connected);
        text(metrics_,
             m.anchored || m.synced
                 ? std::format("位置 {:+.3f} rad ({:+.1f}°) · 速度 {:+.2f} rad/s · 转矩 {:+.2f} N·m · 母线 "
                               "{:.1f} V · 温度 {:.1f} °C",
                               m.position, m.position * 360 / turn, m.velocity, m.torque, m.vbus, m.temp_c)
                 : "位置 — · 速度 — · 转矩 — · 母线 — · 温度 —");
        controls(m);
    }
};

class RobStrideUi final : public IDeviceUiPlugin {
public:
    std::string_view family_id() const noexcept override { return "robstride"; }
    DeviceBrandMeta brand_meta() const override {
        return {"robstride",
                "灵足 RobStride",
                "EL05 / RS00~06 / RS10P",
                "CAN 2.0 Ext",
                "/org/wispcan/canopy/brands/robstride.png",
                "canopy-motor-symbolic",
                "RS",
                true};
    }
    DeviceBindForm* create_bind_form(CanopySession& s, std::function<void()> close) const override {
        return Gtk::make_managed<RobStrideBindForm>(s, std::move(close), false);
    }
    DeviceCardBase* create_card(CanopySession& s, const DeviceInstanceSnapshot& d) const override {
        return Gtk::make_managed<RobStrideCard>(s, d);
    }
    DeviceDetailPanelBase* create_detail_panel(CanopySession& s,
                                               const DeviceInstanceSnapshot& d) const override {
        return make_robstride_detail_panel(s, d);
    }
};

class CyberGearUi final : public IDeviceUiPlugin {
public:
    std::string_view family_id() const noexcept override { return "cybergear"; }
    DeviceBrandMeta brand_meta() const override {
        return {"cybergear",
                "小米 CyberGear",
                "微电机 · 运控 / 位置 / 速度 / 电流",
                "CAN 2.0 Ext",
                "/org/wispcan/canopy/brands/cybergear.png",
                "canopy-motor-symbolic",
                "CG",
                true};
    }
    DeviceBindForm* create_bind_form(CanopySession& s, std::function<void()> close) const override {
        return Gtk::make_managed<RobStrideBindForm>(s, std::move(close), true);
    }
    DeviceCardBase* create_card(CanopySession& s, const DeviceInstanceSnapshot& d) const override {
        return Gtk::make_managed<RobStrideCard>(s, d);
    }
    DeviceDetailPanelBase* create_detail_panel(CanopySession& s,
                                               const DeviceInstanceSnapshot& d) const override {
        return make_robstride_detail_panel(s, d);
    }
};
} // namespace
std::shared_ptr<const IDeviceUiPlugin> make_robstride_ui() {
    return std::make_shared<RobStrideUi>();
}
std::shared_ptr<const IDeviceUiPlugin> make_cybergear_ui() {
    return std::make_shared<CyberGearUi>();
}
} // namespace canopy::ui
