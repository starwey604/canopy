#include "cubemars_ui.h"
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
using Mode = CubeMarsControlMode;
using Proto = CubeMarsProtocol;
constexpr double kTurn = 2.0 * std::numbers::pi;
constexpr auto vertical = Gtk::Orientation::VERTICAL;

std::vector<Glib::ustring> model_names() {
    std::vector<Glib::ustring> names;
    names.reserve(cm::presets.size());
    for (auto& p : cm::presets)
        names.emplace_back(std::format("{} (KV{} · ±{:.0f} N·m)", p.name, p.kv, p.limits.t_max));
    return names;
}

std::vector<Glib::ustring> protocol_names() {
    return {
        "V4 · CAN FD / 通用参数 (推荐)",
        "V3 · AK 3.0 扩展帧",
        "V2 · AK 2.0 伺服 / 标准 MIT",
    };
}

Proto index_to_proto(unsigned idx) {
    switch (idx) {
    case 0: return Proto::V4;
    case 1: return Proto::V3;
    default: return Proto::V2;
    }
}

unsigned proto_to_index(Proto p) {
    switch (p) {
    case Proto::V4: return 0;
    case Proto::V3: return 1;
    case Proto::V2: return 2;
    }
    return 0;
}

class CubeMarsBindForm final : public DeviceBindForm {
    CanopySession& session_;
    Gtk::Entry name_;
    Gtk::DropDown protocol_{protocol_names()};
    Gtk::DropDown model_{model_names()};
    Gtk::SpinButton drive_id_;
    Gtk::Label id_hex_, progress_, error_;
    Gtk::Button scan_{"扫描在线电机 (0x68~0x69, 1~8)"}, bind_{"绑定电机"};
    Gtk::Box results_{vertical, 4};
    Gtk::DropDown frequency_{
        std::vector<Glib::ustring>{"100 Hz (10 ms)", "200 Hz (5 ms)", "500 Hz (2 ms)", "1000 Hz (1 ms)"}};
    cubemars::LimitsEditor limits_;
    sigc::connection timer_, refresh_;
    uint64_t epoch_{}, sequence_{};
    int rounds_{};
    std::map<uint32_t, uint64_t> baseline_;
    struct FoundNode {
        double pos_deg{};
        bool fd{};
    };
    std::map<uint8_t, FoundNode> found_;

    CubeMarsBindConfig config() const {
        constexpr uint32_t periods[]{10000, 5000, 2000, 1000};
        return {uint8_t(drive_id_.get_value_as_int()),
                CubeMarsModel(model_.get_selected()),
                {periods[frequency_.get_selected()], index_to_proto(protocol_.get_selected()),
                 limits_.value()}};
    }

    void validate() {
        auto c = config();
        auto placeholder = std::format("CubeMars {} #{}", cm::preset(c.model).name, c.drive_id);
        if (name_.get_placeholder_text().raw() != placeholder)
            name_.set_placeholder_text(placeholder);
        text(id_hex_, std::format("0x{:02X}", c.drive_id));
        auto s = session_.snapshot();
        auto msg = cubemars_binding_error(s.devices, c);
        text(error_, msg);
        error_.set_visible(!msg.empty());
        scan_.set_sensitive(!rounds_ && can_send(s) && c.config.protocol != Proto::V2);
        bind_.set_sensitive(msg.empty());
    }

    static bool is_feedback(const CanFrame& f) {
        return f.source == FrameSource::Rx && cm::is_known_ext_frame(f) &&
               cm::packet(f) == cm::Packet::Feedback && cm::decode_feedback_29(f).has_value();
    }

    void collect(const CanFrame& f) {
        if (!is_feedback(f))
            return;
        auto fb = *cm::decode_feedback_29(f);
        found_[cm::drive_id(f)] = {fb.position_deg, f.fd};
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
            if (is_feedback(r.latest) && r.count > baseline_[r.key.id])
                collect(r.latest);
        for (auto& f : session_.trace_since(sequence_, snap))
            collect(f);
        sequence_ = snap.trace_sequence;
        if (--rounds_)
            return true;
        text(progress_, found_.empty() ? "未发现电机" : "点击下方节点填入 ID");
        for (auto& [id, info] : found_) {
            auto& chip = *Gtk::make_managed<Gtk::Button>(
                std::format("#{} (0x{:02X}) · {:+.1f}°{}", id, id, info.pos_deg, info.fd ? " · FD" : ""));
            chip.add_css_class("canopy-rs-node");
            chip.signal_clicked().connect([this, id, fd = info.fd] {
                drive_id_.set_value(id);
                if (fd)
                    protocol_.set_selected(proto_to_index(Proto::V4));
                validate();
            });
            results_.append(chip);
        }
        validate();
        return false;
    }

    void scan() {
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
            if (is_feedback(r.latest))
                baseline_[r.key.id] = r.count;
        const bool fd = s.config.fd && config().config.protocol == Proto::V4;
        constexpr uint8_t probe_ids[]{104, 105, 1, 2, 3, 4, 5, 6, 7, 8};
        for (uint8_t id : probe_ids) {
            if (!session_.send_frame(cm::disable(id, fd))) {
                text(progress_, "发送失败");
                return validate();
            }
        }
        scan_.set_sensitive(false);
        text(progress_, "扫描中…");
        rounds_ = 6;
        timer_ = Glib::signal_timeout().connect(sigc::mem_fun(*this, &CubeMarsBindForm::poll), 60);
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
    CubeMarsBindForm(CanopySession& s, std::function<void()> close)
        : DeviceBindForm(vertical, 8), session_(s) {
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
        protocol_.set_name("cubemars-protocol");
        model_.set_name("cubemars-model");
        drive_id_.set_name("cubemars-id");
        numeric(drive_id_, 1, 255, 1, 0, 104);
        field(*this, "名称", name_);
        field(*this, "协议版本", protocol_);
        field(*this, "电机型号", model_);
        field(*this, "电机 ID", drive_id_, &id_hex_);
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

        auto refresh = sigc::mem_fun(*this, &CubeMarsBindForm::validate);
        drive_id_.signal_value_changed().connect(refresh);
        protocol_.property_selected().signal_changed().connect(refresh);
        frequency_.property_selected().signal_changed().connect(refresh);
        limits_.on_change(refresh);
        model_.property_selected().signal_changed().connect([this] {
            limits_.set_model(CubeMarsModel(model_.get_selected()));
            validate();
        });
        scan_.signal_clicked().connect(sigc::mem_fun(*this, &CubeMarsBindForm::scan));
        signal_unmap().connect(sigc::mem_fun(*this, &CubeMarsBindForm::stop_timers));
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
            drive_id_.update();
            validate();
            if (!bind_.get_sensitive())
                return;
            auto name = name_.get_text();
            if (name.empty())
                name = name_.get_placeholder_text();
            if (session_.bind_device("cubemars", name.raw(), config()))
                close();
            else {
                text(error_, "无法绑定，请检查 ID 和总线状态");
                error_.show();
            }
        });
        validate();
    }

    ~CubeMarsBindForm() override { stop_timers(); }

    void focus_initial() override {
        drive_id_.grab_focus();
        drive_id_.select_region(0, -1);
    }

    bool prefill(const CanFrame& f) override {
        if (!cm::is_known_ext_frame(f) || !cm::valid_id(cm::drive_id(f)))
            return false;
        drive_id_.set_value(cm::drive_id(f));
        if (f.fd)
            protocol_.set_selected(proto_to_index(Proto::V4));
        validate();
        return true;
    }
};

class CubeMarsCard final : public DeviceCardBase {
    static constexpr std::array modes{Mode::Mit,      Mode::PosSpeed, Mode::Position, Mode::Velocity,
                                      Mode::Current,  Mode::Duty,     Mode::Brake};
    CanopySession& session_;
    uint64_t id_;
    Gtk::Label proto_pill_, binding_, state_, fault_, metrics_;
    Gtk::ToggleButton enable_{"使能"};
    Gtk::Button zero_{"设零"}, remove_{"×"};
    Glib::RefPtr<Gtk::SizeGroup> heights_{Gtk::SizeGroup::create(Gtk::SizeGroup::Mode::VERTICAL)};
    Gtk::Box alert_, controls_{Gtk::Orientation::HORIZONTAL, 8};
    ModeSegmentedBar bar_{"运控 MIT", "位置速度", "位置", "速度", "电流", "占空比", "刹车"};
    DualTrackSlider slider_{SliderConfig{}};
    std::array<Gtk::SpinButton, 5> inputs_;
    std::array<Gtk::Label, 5> captions_;
    std::array<std::optional<std::pair<double, double>>, 7> bounds_;
    std::optional<double> center_;
    size_t index_{};
    bool active_{}, syncing_{};

    void send(CubeMarsCommand cmd) { session_.send_device_command(id_, std::move(cmd)); }

    void target() {
        if (!active_ || syncing_)
            return;
        auto value = [&](int i) { return inputs_[i].get_value(); };
        double x = value(0);
        switch (modes[index_]) {
        case Mode::Mit: send(CubeMarsMit{x, value(3), value(1), value(2), value(4)}); break;
        case Mode::PosSpeed: send(CubeMarsPosSpeed{x, value(1), value(2)}); break;
        case Mode::Position: send(CubeMarsPosition{x}); break;
        case Mode::Velocity: send(CubeMarsVelocity{x}); break;
        case Mode::Current: send(CubeMarsCurrent{x}); break;
        case Mode::Duty: send(CubeMarsDuty{x}); break;
        case Mode::Brake: send(CubeMarsBrake{x}); break;
        }
    }

    void controls(const CubeMarsState& m) {
        syncing_ = true;
        auto next = size_t(std::ranges::find(modes, m.mode) - modes.begin());
        bool changed = index_ != next;
        index_ = next;
        bar_.set_active_index(int(index_));
        controls_.set_sensitive(active_);
        auto l = m.binding.limits();
        auto field = [&](size_t i, const char* caption, double lo, double hi, double v, double step = 0.1,
                         int digits = 2) {
            text(captions_[i], caption);
            auto& spin = inputs_[i];
            if (changed || !cubemars::editing(spin))
                numeric(spin, lo, hi, step, digits, v);
        };
        SliderConfig cfg;
        std::optional<double> measured;
        bool valid = m.anchored || m.measured;
        double x{};
        size_t count = 1;
        if (changed || !valid)
            center_.reset();
        const double max_pos_rad = cm::deg_to_rad(36000.0);
        const double max_erpm_rad_s = cm::erpm_to_rad_s(327670.0, l);
        const double max_vel_rad_s = std::min(l.v_max, cm::erpm_to_rad_s(100000.0, l));
        switch (m.mode) {
        case Mode::Mit:
            cfg = {-l.p_max, l.p_max, 0.001, 0.1, 3, "rad", "目标位置", true, true, -l.p_max, l.p_max};
            x = std::clamp(m.mit.p_des, -l.p_max, l.p_max);
            if (valid)
                measured = std::clamp(m.position_rad, -l.p_max, l.p_max);
            field(1, "Kp", 0, l.kp_max, m.mit.kp);
            field(2, "Kd", 0, l.kd_max, m.mit.kd, 0.01, 3);
            field(3, "速度 (rad/s)", -l.v_max, l.v_max, m.mit.v_des);
            field(4, "前馈转矩 (N·m)", -l.t_max, l.t_max, m.mit.t_ff, 0.01, 3);
            count = 5;
            break;
        case Mode::PosSpeed:
        case Mode::Position:
            if (valid)
                measured = m.position_rad;
            if (!center_ || !active_)
                center_ = measured;
            cfg = center_ ? SliderConfig{*center_ - kTurn, *center_ + kTurn} : SliderConfig{-12.56, 12.56};
            cfg.hard_min = -max_pos_rad;
            cfg.hard_max = max_pos_rad;
            cfg.caption = "目标位置";
            x = !active_ && valid           ? m.position_rad
                : m.mode == Mode::PosSpeed  ? m.pos_speed.pos_rad
                                            : m.position_target.pos_rad;
            if (m.mode == Mode::PosSpeed) {
                field(1, "速度 (rad/s)", 0, max_erpm_rad_s, m.pos_speed.speed_rad_s);
                field(2, "加速度 (rad/s²)", 0, max_erpm_rad_s, m.pos_speed.accel_rad_s2);
                count = 3;
            }
            break;
        case Mode::Velocity:
            cfg = {-max_vel_rad_s, max_vel_rad_s, 0.05, 1.0, 2, "rad/s", "目标速度", true, true,
                   -max_vel_rad_s, max_vel_rad_s};
            x = m.velocity_target.speed_rad_s;
            if (m.measured)
                measured = m.velocity_rad_s;
            break;
        case Mode::Current:
            cfg = {-l.i_max, l.i_max, 0.01, 0.5, 3, "A", "目标电流", true, true, -l.i_max, l.i_max};
            x = m.current_target.iq_a;
            if (m.measured)
                measured = m.current_a;
            break;
        case Mode::Duty:
            cfg = {-1.0, 1.0, 0.005, 0.05, 3, "", "占空比", true, true, -1.0, 1.0};
            x = m.duty_target.duty;
            break;
        case Mode::Brake:
            cfg = {0.0, l.i_max, 0.05, 0.5, 2, "A", "刹车电流", true, true, 0.0, l.i_max};
            x = m.brake_target.brake_a;
            break;
        }
        const char* primary_caption = m.mode == Mode::Current    ? "目标电流 (A)"
                                      : m.mode == Mode::Velocity ? "目标速度 (rad/s)"
                                      : m.mode == Mode::Duty     ? "占空比 (-1~1)"
                                      : m.mode == Mode::Brake    ? "刹车电流 (A)"
                                                                 : "目标位置 (rad)";
        field(0, primary_caption, cfg.hard_min, cfg.hard_max, x, cfg.step, cfg.precision);
        for (size_t i = 1; i < inputs_.size(); ++i)
            inputs_[i].get_parent()->set_visible(i < count);
        cfg.apply_window(bounds_[index_], x);
        slider_.configure(cfg);
        slider_.update(x, measured, active_);
        syncing_ = false;
    }

public:
    CubeMarsCard(CanopySession& s, const DeviceInstanceSnapshot& dev)
        : DeviceCardBase(vertical, 6), session_(s), id_(dev.instance_id) {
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
        proto_pill_.add_css_class("canopy-pill-idle");
        binding_.add_css_class("canopy-id-chip");
        binding_.add_css_class("canopy-mono");
        for (auto w : {&model, &proto_pill_, &binding_}) {
            w->set_valign(Gtk::Align::CENTER);
            head.append(*w);
        }
        state_.add_css_class("canopy-motor-status");
        auto& detail = *Gtk::make_managed<Gtk::Button>("详情");
        detail.set_name("motor-detail");
        zero_.set_tooltip_text("设置临时原点（断电消除）；永久零点请在详情页高危维护中操作");
        remove_.set_tooltip_text("移除电机");
        for (auto w : std::initializer_list<Gtk::Widget*>{&state_, &enable_, &zero_, &detail, &remove_}) {
            heights_->add_widget(*w);
            w->set_valign(Gtk::Align::CENTER);
            head.append(*w);
        }
        append(head);
        enable_.signal_clicked().connect([this] { session_.set_device_enabled(id_, enable_.get_active()); });
        zero_.signal_clicked().connect([this] { send(CubeMarsSetOrigin{false}); });
        detail.signal_clicked().connect([this] { detail_requested.emit(); });
        remove_.signal_clicked().connect([this] { session_.unbind_device(id_); });

        alert_.add_css_class("canopy-banner-err");
        fault_.set_hexpand(true);
        fault_.set_xalign(0);
        fault_.set_wrap(true);
        alert_.append(fault_);
        append(alert_);

        metrics_.add_css_class("canopy-mono");
        metrics_.add_css_class("canopy-metrics-strip");
        metrics_.set_xalign(0);
        metrics_.set_wrap(true);
        append(metrics_);

        bar_.set_halign(Gtk::Align::START);
        bar_.selected.connect([this](int i) {
            active_ = false;
            send(modes.at(size_t(i)));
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
            spin.signal_value_changed().connect(sigc::mem_fun(*this, &CubeMarsCard::target));
            group.append(spin);
            controls_.append(group);
        }
        append(controls_);
    }

    void update(const SessionSnapshot& s, const DeviceInstanceSnapshot& dev) override {
        auto& m = *std::static_pointer_cast<const CubeMarsState>(dev.state);
        bool online = s.connected && s.channel_started;
        bool idle = can_send(s) && !m.pending;
        active_ = can_send(s) && m.enabled && !m.faulted;
        text(proto_pill_, std::string(cm::protocol_name(m.binding.config.protocol)));
        text(binding_, std::format("#{} (0x{:02X}){}", m.binding.drive_id, m.binding.drive_id,
                                   m.bus_fd && m.binding.config.protocol == Proto::V4 ? " · FD" : ""));
        text(state_, !online      ? "离线"
                     : m.faulted  ? "故障"
                     : m.pending  ? "通信中"
                     : m.enabled  ? "已使能"
                     : m.anchored ? "未使能"
                                  : "等待反馈");
        pill(state_, !online      ? "idle"
                     : m.faulted  ? "err"
                     : m.pending  ? "warn"
                     : m.enabled  ? "ok"
                     : m.anchored ? "idle"
                                  : "warn");
        enable_.set_active(m.enabled);
        auto action = m.enabled ? "失能" : "使能";
        if (enable_.get_label() != action)
            enable_.set_label(action);
        style(enable_, "canopy-primary", !m.enabled);
        enable_.set_sensitive(m.enabled || (idle && !m.faulted));
        zero_.set_sensitive(idle && !m.enabled && !m.faulted);
        remove_.set_sensitive(!upgrading(s) && !m.enabled && !m.pending);
        alert_.set_visible(m.faulted);
        text(fault_, std::format("故障 ({})：{}", m.error_code, m.fault_text));
        bar_.set_sensitive(idle || !s.connected);
        if (m.anchored || m.measured) {
            std::string extra_temp =
                m.has_motor_temp ? std::format(" / 电机 {:.0f} °C", m.motor_temp_c) : std::string{};
            text(metrics_,
                 std::format("位置 {:+.3f} rad ({:+.2f}°{}) · 速度 {:+.2f} rad/s ({:.0f} ERPM) · Iq {:+.2f} A "
                             "({:+.2f} N·m) · 温度 {:.0f} °C{}",
                             m.position_rad, m.position_deg,
                             m.has_2a_pos || m.feedback_format == cm::FeedbackFormat::FdPreset1_12B ||
                                     m.feedback_format == cm::FeedbackFormat::FdPreset2_12B
                                 ? " 4B"
                                 : "",
                             m.velocity_rad_s, m.speed_erpm, m.current_a, m.torque_nm, m.driver_temp_c,
                             extra_temp));
        } else {
            text(metrics_, "位置 — · 速度 — · Iq — · 温度 —");
        }
        controls(m);
    }
};

class CubeMarsUi final : public IDeviceUiPlugin {
public:
    std::string_view family_id() const noexcept override { return "cubemars"; }
    DeviceBrandMeta brand_meta() const override {
        return {"cubemars",
                "CubeMars",
                "AK / AKE / AKH 系列 · V3 / V4 CAN FD",
                "CAN / CAN FD",
                "/org/wispcan/canopy/brands/cubemars.png",
                "canopy-motor-symbolic",
                "CM",
                true};
    }
    DeviceBindForm* create_bind_form(CanopySession& s, std::function<void()> close) const override {
        return Gtk::make_managed<CubeMarsBindForm>(s, std::move(close));
    }
    DeviceCardBase* create_card(CanopySession& s, const DeviceInstanceSnapshot& d) const override {
        return Gtk::make_managed<CubeMarsCard>(s, d);
    }
    DeviceDetailPanelBase* create_detail_panel(CanopySession& s,
                                               const DeviceInstanceSnapshot& d) const override {
        return make_cubemars_detail_panel(s, d);
    }
};
} // namespace

std::shared_ptr<const IDeviceUiPlugin> make_cubemars_ui() {
    return std::make_shared<CubeMarsUi>();
}
} // namespace canopy::ui
