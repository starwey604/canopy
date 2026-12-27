#include "lingkong_ui.h"
#include "../../ui/widgets.h"
#include "canopy/ui/dual_track_slider.h"
#include "canopy/ui/mode_segmented_bar.h"
#include <glibmm/main.h>
#include <gtkmm/checkbutton.h>
#include <gtkmm/dropdown.h>
#include <gtkmm/expander.h>
#include <gtkmm/sizegroup.h>
#include <map>
#include <numbers>

namespace canopy::ui {
namespace {
using Protocol = LingKongProtocol;
using Series = LingKongSeries;
using Mode = LingKongControlMode;
constexpr double turn = 2 * std::numbers::pi;

class LingKongBindForm final : public DeviceBindForm {
    CanopySession& session_;
    Gtk::Entry name_;
    Gtk::SpinButton node_, gear_, kt_;
    Gtk::DropDown series_{
        std::vector<Glib::ustring>{"MF / MHF · 直驱电流环", "MG · 行星减速关节", "MS · 直驱开环电压"}};
    Gtk::DropDown protocol_{
        std::vector<Glib::ustring>{"自动探测 (V2.40 / V2.36)", "强制 V2.40 (新固件)", "强制 V2.36 (老固件)"}};
    Gtk::DropDown ack_{std::vector<Glib::ustring>{"同 ID 0x140+ID", "分离 ID 0x180+ID"}};
    Gtk::DropDown frequency_{
        std::vector<Glib::ustring>{"100 Hz (10 ms)", "200 Hz (5 ms)", "500 Hz (2 ms)", "1000 Hz (1 ms)"}};
    Gtk::DropDown counts_{
        std::vector<Glib::ustring>{"65536 (16/18/19-bit 默认)", "32768 (15-bit)", "16384 (14-bit)"}};
    Gtk::CheckButton extended_{"扩展帧 (29-bit)"}, manual_{"手动减速比 R"};
    Gtk::Button scan_{"扫描在线电机 (1~8)"}, bind_{"绑定电机"};
    Gtk::Box results_{Gtk::Orientation::VERTICAL, 4};
    Gtk::Label error_, progress_;
    sigc::connection timer_, refresh_;
    std::map<uint32_t, uint16_t> found_;
    std::map<uint32_t, uint64_t> baseline_;
    uint64_t epoch_{}, sequence_{};
    int rounds_{};

    LingKongBindConfig config() const {
        constexpr Protocol versions[]{Protocol::Auto, Protocol::V240, Protocol::V236};
        constexpr uint32_t periods[]{10000, 5000, 2000, 1000};
        LingKongBindConfig c;
        c.node_id = node_.get_value_as_int();
        c.series = Series(series_.get_selected());
        c.protocol_pref = versions[protocol_.get_selected()];
        c.extended = extended_.get_active();
        c.different_ack_id = ack_.get_selected();
        c.config.control_period_us = periods[frequency_.get_selected()];
        c.config.encoder_cpr = lingkong::counts[counts_.get_selected()];
        if (manual_.get_active())
            c.config.manual_gear_ratio = gear_.get_value();
        if (c.series != Series::Ms)
            c.config.kt_nm_per_a = kt_.get_value();
        return c;
    }
    void validate() {
        auto c = config();
        constexpr const char* names[]{"MF", "MG", "MS"};
        auto placeholder = std::format("翎控 {} #{}", names[int(c.series)], c.node_id);
        if (name_.get_placeholder_text().raw() != placeholder)
            name_.set_placeholder_text(placeholder);
        gear_.set_sensitive(manual_.get_active());
        kt_.set_sensitive(c.series != Series::Ms);
        auto snap = session_.snapshot();
        scan_.set_sensitive(!rounds_ && can_send(snap));
        auto msg = lingkong_binding_error(snap.devices, c);
        text(error_, msg);
        error_.set_visible(!msg.empty());
        bind_.set_sensitive(msg.empty());
    }
    bool candidate(const CanFrame& f) const {
        return f.source == FrameSource::Rx && f.extended == extended_.get_active() && lk::valid_frame(f) &&
               (f.id & 63) <= 8;
    }
    void collect(const CanFrame& f) {
        if (!candidate(f))
            return;
        if (f.data[0] == 0x40 && f.data[1] == 3 && lk::u16(f, 2) == 0xe042)
            found_[f.id] = lk::u16(f, 4);
        else if (f.data[0] == 0x9a)
            found_.try_emplace(f.id, 0);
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
            if (candidate(r.latest) && r.count > baseline_[r.key.id])
                collect(r.latest);
        // Both replies share a row. Recover the earlier one from this scan only.
        for (auto& f : session_.trace_since(sequence_, snap))
            collect(f);
        sequence_ = snap.trace_sequence;
        if (--rounds_)
            return true;
        text(progress_, found_.empty() ? "未发现电机" : "请选择节点并确认系列");
        for (auto [id, fw] : found_) {
            auto version = fw ? std::format("V2.40 FW {:.2f}", fw / 100.) : "V2.36";
            auto* chip =
                Gtk::make_managed<Gtk::Button>(std::format("#{} · {} · 0x{:03X}", id & 63, version, id));
            chip->add_css_class("canopy-lk-node");
            chip->signal_clicked().connect([this, id, fw] {
                protocol_.set_selected(fw ? 1 : 2);
                node_.set_value(id & 63);
                ack_.set_selected(id >= 0x181);
                validate();
            });
            results_.append(*chip);
        }
        validate();
        return false;
    }
    void reset_scan() {
        timer_.disconnect();
        rounds_ = 0;
        found_.clear();
        baseline_.clear();
        while (auto* w = results_.get_first_child())
            results_.remove(*w);
        text(progress_, "");
    }
    void scan() {
        reset_scan();
        auto s = session_.snapshot();
        if (!can_send(s))
            return validate();
        epoch_ = s.capture_epoch;
        sequence_ = s.trace_sequence;
        for (auto& r : s.rows)
            if (candidate(r.latest))
                baseline_[r.key.id] = r.count;
        for (unsigned id = 0x141; id <= 0x148; ++id)
            for (auto f : {lk::param(Protocol::V240, {0xe042}, false), lk::request(0x9a)}) {
                f.id = id;
                f.extended = extended_.get_active();
                if (!session_.send_frame(f)) {
                    text(progress_, "发送失败");
                    return validate();
                }
            }
        scan_.set_sensitive(false);
        text(progress_, "扫描中…");
        rounds_ = 7;
        timer_ = Glib::signal_timeout().connect(sigc::mem_fun(*this, &LingKongBindForm::poll), 60);
    }

public:
    LingKongBindForm(CanopySession& s, std::function<void()> close)
        : DeviceBindForm(Gtk::Orientation::VERTICAL, 8), session_(s) {
        set_margin(12);
        auto field = [](Gtk::Box& body, const char* title, Gtk::Widget& w) {
            auto& row = box();
            auto& caption = label(title, "canopy-muted");
            caption.set_size_request(130, -1);
            row.append(caption);
            w.set_hexpand(true);
            row.append(w);
            body.append(row);
        };
        name_.set_name("motor-name");
        node_.set_name("lingkong-node");
        series_.set_name("lingkong-series");
        protocol_.set_name("lingkong-protocol");
        ack_.set_name("lingkong-ack");
        numeric(node_, 1, 63, 1, 0, 1);
        field(*this, "名称", name_);
        field(*this, "节点 ID", node_);
        field(*this, "电机系列", series_);
        field(*this, "协议版本", protocol_);
        auto& row = box();
        row.append(scan_);
        progress_.add_css_class("canopy-muted");
        row.append(progress_);
        append(row);
        append(results_);
        auto& advanced = *Gtk::make_managed<Gtk::Expander>("高级选项");
        auto& body = box(7, Gtk::Orientation::VERTICAL);
        body.set_margin_top(8);
        field(body, "回复 ID 模式", ack_);
        body.append(extended_);
        frequency_.set_selected(1);
        field(body, "控制频率", frequency_);
        auto& ratio = box();
        ratio.append(manual_);
        numeric(gear_, 1. / 65535, 65535, .1, 6, 1);
        gear_.set_hexpand(true);
        ratio.append(gear_);
        body.append(ratio);
        numeric(kt_, 0, 1e5, .001, 3, 0);
        field(body, "力矩常数 Kt (N·m/A)", kt_);
        field(body, "编码器每圈计数", counts_);
        advanced.set_child(body);
        append(advanced);
        error_.add_css_class("canopy-error-text");
        error_.set_wrap(true);
        append(error_);
        bind_.add_css_class("canopy-primary");
        append(bind_);
        auto refresh = sigc::mem_fun(*this, &LingKongBindForm::validate);
        node_.signal_value_changed().connect(refresh);
        protocol_.property_selected().signal_changed().connect([this] {
            node_.set_range(1, protocol_.get_selected() == 2 ? 32 : 63);
            validate();
        });
        series_.property_selected().signal_changed().connect(refresh);
        ack_.property_selected().signal_changed().connect(refresh);
        manual_.signal_toggled().connect(refresh);
        extended_.signal_toggled().connect([this] {
            reset_scan();
            validate();
        });
        scan_.signal_clicked().connect(sigc::mem_fun(*this, &LingKongBindForm::scan));
        signal_unmap().connect([this] {
            refresh_.disconnect();
            timer_.disconnect();
            rounds_ = 0;
        });
        signal_map().connect([this] {
            validate();
            // Adapter state and address claims can change while the modal is open.
            refresh_ = Glib::signal_timeout().connect(
                [this] {
                    validate();
                    return true;
                },
                400);
        });
        bind_.signal_clicked().connect([this, close = std::move(close)] {
            node_.update();
            validate();
            if (!bind_.get_sensitive())
                return;
            auto name = name_.get_text();
            if (name.empty())
                name = name_.get_placeholder_text();
            if (session_.bind_device("lingkong", name.raw(), config()))
                close();
            else {
                text(error_, "无法绑定，请检查节点 ID 和总线状态");
                error_.show();
            }
        });
        validate();
    }
    ~LingKongBindForm() override {
        refresh_.disconnect();
        timer_.disconnect();
    }
    void focus_initial() override {
        node_.grab_focus();
        node_.select_region(0, -1);
    }
    bool prefill(const CanFrame& f) override {
        if (!lk::valid_frame(f))
            return false;
        protocol_.set_selected(0);
        node_.set_value(f.id & 63);
        ack_.set_selected(f.id >= 0x181);
        extended_.set_active(f.extended);
        if (f.data[0] == 0xa0)
            series_.set_selected(unsigned(Series::Ms));
        validate();
        return true;
    }
};

class LingKongCard final : public DeviceCardBase {
    CanopySession& session_;
    uint64_t id_;
    bool ms_, active_{}, syncing_{}, released_{};
    Mode mode_{};
    Gtk::Label model_, protocol_, binding_, state_, fault_, metrics_, caption_, secondary_, soft_;
    Gtk::ToggleButton enable_{"使能"};
    Gtk::Button stop_{"停止"}, brake_, zero_{"设零"}, remove_{"×"}, clear_{"清除故障"};
    Glib::RefPtr<Gtk::SizeGroup> heights_{Gtk::SizeGroup::create(Gtk::SizeGroup::Mode::VERTICAL)};
    Gtk::Box alert_, controls_, steps_, direction_box_;
    ModeSegmentedBar modes_;
    DualTrackSlider slider_{SliderConfig{}};
    Gtk::SpinButton target_, limit_, step_, step_speed_;
    Gtk::Button reverse_{"- 反向步进"}, forward_{"+ 正向步进"};
    Gtk::DropDown direction_{std::vector<Glib::ustring>{"正向 (0)", "反向 (1)"}};
    std::array<std::optional<std::pair<double, double>>, 5> bounds_;
    std::optional<double> position_center_;
    LingKongTarget command_;
    void send(LingKongCommand c) { session_.send_device_command(id_, std::move(c)); }
    void target(double value) {
        if (!active_ || syncing_ || mode_ == Mode::Increment)
            return;
        command_.value = value;
        send(command_);
    }
    void controls(const LingKongState& m) {
        syncing_ = true;
        bool changed = mode_ != m.mode;
        mode_ = m.mode;
        modes_.set_active_index(int(mode_));
        bool direct = mode_ == Mode::TorqueOrPower;
        bool speed = mode_ == Mode::Speed;
        bool single = mode_ == Mode::SinglePos;
        bool increment = mode_ == Mode::Increment;
        controls_.set_visible(!increment);
        controls_.set_sensitive(active_);
        steps_.set_visible(increment);
        reverse_.set_sensitive(increment && active_ && m.verified);
        forward_.set_sensitive(increment && active_ && m.verified);
        if (changed || !active_ || !m.anchored)
            position_center_.reset();
        secondary_.set_visible(!direct);
        limit_.set_visible(!direct);
        direction_box_.set_visible(single);
        soft_.set_visible(direct && !ms_);
        const double cap = ms_ ? 850 : 2048 * m.i_scale_a_per_lsb;
        const double soft = ms_ ? 850 : m.binding.config.soft_limit_lsb * m.i_scale_a_per_lsb;
        SliderConfig cfg;
        std::optional<double> measured;
        command_ = {};
        if (direct) {
            cfg = {-soft,
                   soft,
                   ms_ ? 1. : .01,
                   ms_ ? 50. : .5,
                   ms_ ? 0 : 3,
                   ms_ ? "Power" : "A",
                   ms_ ? "开环电压" : "目标电流",
                   true,
                   true,
                   -cap,
                   cap};
            text(caption_, ms_ ? "目标占空比" : "目标电流 (A)");
            text(soft_, std::format("软限幅 ±{:.3f} A · {} LSB", soft, m.binding.config.soft_limit_lsb));
            command_.value = m.output_target;
            if (m.measured)
                measured = m.output;
        } else if (speed) {
            cfg = {-30, 30, .05, 1, 2, "rad/s", "目标速度", true, true, -1e5, 1e5};
            text(caption_, "目标速度 (rad/s)");
            text(secondary_, ms_ ? "功率限制 (0=默认)" : "电流限制 (A, 0=默认)");
            command_.value = m.speed_target_rad_s;
            command_.output_limit = m.output_limit;
            if (m.measured)
                measured = m.velocity;
        } else {
            if (m.anchored || m.measured)
                measured = m.position;
            if (single) {
                cfg = {0, turn, .001, .1, 4, "rad", "单圈位置", false, false, 0, turn};
                text(caption_, "目标单圈 (rad)");
                if (measured)
                    measured = *measured - turn * std::floor(*measured / turn);
                command_.value = m.single_pos_target_rad;
                command_.direction = m.direction;
                direction_.set_selected(m.direction);
            } else {
                // Don't let the slider's coordinate system move under a drag.
                if (!position_center_ || increment)
                    position_center_ = measured;
                cfg = position_center_ ? SliderConfig{*position_center_ - turn, *position_center_ + turn}
                                       : SliderConfig{-12.57, 12.57};
                cfg.caption = increment ? "当前位置" : "多圈位置";
                cfg.editable_bounds = !increment;
                text(caption_, "目标位置 (rad)");
                command_.value = increment || !active_ ? m.position : m.multi_pos_target_rad;
            }
            text(secondary_, "最大速度 (rad/s, 0=不限)");
            command_.max_speed_rad_s = m.max_speed_rad_s;
        }
        cfg.apply_window(bounds_[int(mode_)], command_.value);
        slider_.configure(cfg);
        slider_.update(command_.value, measured, active_ && !increment);
        if (!increment && (changed || !active_ || !lingkong::editing(target_)))
            numeric(target_, cfg.hard_min, cfg.hard_max, cfg.step, cfg.precision, command_.value);
        if (!direct && !increment && (changed || !active_ || !lingkong::editing(limit_)))
            numeric(limit_, 0, speed ? cap : 1e5, speed && ms_ ? 1 : .1, speed && ms_ ? 0 : 2,
                    speed ? m.output_limit : m.max_speed_rad_s);
        syncing_ = false;
    }
    void telemetry(const LingKongState& m) {
        auto pos = m.measured || m.anchored
                       ? std::format("{:+.3f} rad ({:+.1f}°)", m.position, m.position * 360 / turn)
                       : "—";
        auto line = std::format("位置 {} · 速度 {} · ", pos,
                                m.measured ? std::format("{:+.2f} rad/s", m.velocity) : "—");
        line += ms_ ? "Power " : "电流 ";
        if (!m.measured)
            line += "—";
        else if (ms_)
            line += std::format("{:+.0f}", m.output);
        else {
            line += std::format("{:+.2f} A", m.output);
            if (m.binding.config.kt_nm_per_a > 0)
                line += std::format(" · {:+.2f} N·m", m.torque_nm);
        }
        line += std::format(" · 母线 {:.1f} V · 温度 {} °C", m.state1.voltage,
                            m.measured ? m.state2.temperature : m.state1.temperature);
        text(metrics_, line);
    }

public:
    LingKongCard(CanopySession& s, const DeviceInstanceSnapshot& dev)
        : DeviceCardBase(Gtk::Orientation::VERTICAL, 6), session_(s), id_(dev.instance_id),
          ms_(std::static_pointer_cast<const LingKongState>(dev.state)->binding.series == Series::Ms),
          modes_{ms_ ? "开环电压" : "电流", "速度", "多圈位置", "单圈位置", "增量"} {
        for (auto css : {"canopy-surface", "canopy-card", "canopy-motor-bar"})
            add_css_class(css);
        auto& head = box(7);
        head.add_css_class("canopy-motor-header");
        head.append(icon("motor", 20));
        auto& title = label(dev.name, "canopy-heading");
        expand(title);
        title.set_tooltip_text(dev.name);
        head.append(title);
        model_.add_css_class("canopy-pill-wisp");
        model_.set_max_width_chars(20);
        model_.set_ellipsize(Pango::EllipsizeMode::END);
        protocol_.add_css_class("canopy-pill-idle");
        binding_.add_css_class("canopy-id-chip");
        binding_.add_css_class("canopy-mono");
        for (auto w : {&model_, &protocol_, &binding_}) {
            w->set_valign(Gtk::Align::CENTER);
            head.append(*w);
        }
        state_.add_css_class("canopy-motor-status");
        auto& detail = *Gtk::make_managed<Gtk::Button>("详情");
        detail.set_name("motor-detail");
        remove_.set_tooltip_text("移除电机");
        for (Gtk::Widget* w : std::initializer_list<Gtk::Widget*>{&state_, &enable_, &stop_, &brake_, &zero_,
                                                                  &detail, &remove_}) {
            heights_->add_widget(*w);
            w->set_valign(Gtk::Align::CENTER);
            head.append(*w);
        }
        append(head);
        enable_.signal_clicked().connect([this] { session_.set_device_enabled(id_, enable_.get_active()); });
        stop_.signal_clicked().connect([this] { send(LingKongStop{}); });
        brake_.signal_clicked().connect([this] { send(LingKongBrake{uint8_t(!released_)}); });
        zero_.signal_clicked().connect([this] { send(LingKongMaintenance::RamZero); });
        detail.signal_clicked().connect([this] { detail_requested.emit(); });
        remove_.signal_clicked().connect([this] { session_.unbind_device(id_); });
        clear_.signal_clicked().connect([this] { send(LingKongClearFaults{}); });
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
        modes_.set_halign(Gtk::Align::START);
        modes_.selected.connect([this](int i) {
            active_ = false; // do not replay the old row into the new control mode
            send(Mode(i));
        });
        append(modes_);
        slider_.changed.connect([this](double x) { target(x); });
        slider_.bounds_changed.connect([this](double a, double b) { bounds_[int(mode_)] = std::pair{a, b}; });
        append(slider_);
        for (auto w : {&controls_, &steps_}) {
            w->set_spacing(8);
            w->add_css_class("canopy-param-row");
            append(*w);
        }
        for (auto w : {&caption_, &secondary_, &soft_})
            w->add_css_class("canopy-muted");
        for (auto w : {&target_, &limit_, &step_, &step_speed_}) {
            w->set_width_chars(7);
            w->set_max_width_chars(11);
        }
        controls_.append(caption_);
        controls_.append(target_);
        controls_.append(soft_);
        direction_box_.set_spacing(6);
        direction_box_.append(label("方向", "canopy-muted"));
        direction_box_.append(direction_);
        controls_.append(direction_box_);
        controls_.append(secondary_);
        controls_.append(limit_);
        target_.signal_value_changed().connect([this] { target(target_.get_value()); });
        direction_.property_selected().signal_changed().connect([this] {
            if (!syncing_ && mode_ == Mode::SinglePos) {
                command_.direction = direction_.get_selected();
                target(command_.value);
            }
        });
        limit_.signal_value_changed().connect([this] {
            if (syncing_)
                return;
            if (mode_ == Mode::Speed)
                command_.output_limit = limit_.get_value();
            else
                command_.max_speed_rad_s = limit_.get_value();
            target(command_.value);
        });
        numeric(step_, .001, 1000, .1, 4, .7854);
        numeric(step_speed_, 0, 1e5, .1, 2, 3.14);
        steps_.append(label("步进量 (rad)", "canopy-muted"));
        steps_.append(step_);
        steps_.append(label("最大速度 (rad/s, 0=不限)", "canopy-muted"));
        steps_.append(step_speed_);
        for (int sign : {-1, 1}) {
            auto& b = sign < 0 ? reverse_ : forward_;
            b.signal_clicked().connect([this, sign, &b] {
                if (active_ && mode_ == Mode::Increment && b.is_sensitive())
                    send(LingKongStepIncrement{sign * step_.get_value(), step_speed_.get_value()});
            });
            steps_.append(b);
        }
    }
    void update(const SessionSnapshot& s, const DeviceInstanceSnapshot& dev) override {
        auto& m = *std::static_pointer_cast<const LingKongState>(dev.state);
        bool online = s.connected && s.channel_started;
        bool ready = can_send(s) && !m.calibrating && !m.rebooting;
        bool idle = ready && !m.pending && m.detected_protocol != Protocol::Auto;
        active_ = ready && m.enabled && !m.faulted;
        text(model_, dev.model);
        text(protocol_, lingkong::protocol_name(m.detected_protocol));
        text(binding_, dev.binding_summary);
        text(state_, !online                    ? "离线"
                     : m.faulted                ? "故障"
                     : m.calibrating            ? "校准中"
                     : m.rebooting              ? "重启中"
                     : m.pending || !m.anchored ? "同步中"
                     : m.enabled                ? "已使能"
                                                : "未使能");
        pill(state_, !online ? "idle" : m.faulted ? "err" : m.enabled ? "ok" : !idle ? "warn" : "idle");
        enable_.set_active(m.enabled);
        auto action = m.enabled ? "失能" : "使能";
        if (enable_.get_label() != action)
            enable_.set_label(action);
        style(enable_, "canopy-primary", !m.enabled);
        enable_.set_sensitive(m.enabled || (idle && !m.faulted && m.anchored));
        stop_.set_visible(m.enabled);
        stop_.set_sensitive(active_);
        released_ = m.brake_released;
        auto brake = released_ ? "抱闸: 吸合" : "抱闸: 释放";
        if (brake_.get_label() != brake)
            brake_.set_label(brake);
        brake_.set_visible(m.brake_supported);
        brake_.set_sensitive(idle);
        zero_.set_sensitive(idle && !m.enabled && !m.faulted && m.synced);
        remove_.set_sensitive(!upgrading(s) && !m.enabled && !m.rebooting && !m.calibrating && !m.pending);
        alert_.set_visible(m.faulted);
        text(fault_, "故障：" + m.fault_text);
        clear_.set_sensitive(idle && !m.enabled);
        modes_.set_sensitive(ready || !s.connected);
        telemetry(m);
        controls(m);
    }
};

class LingKongUi final : public IDeviceUiPlugin {
public:
    std::string_view family_id() const noexcept override { return "lingkong"; }
    DeviceBrandMeta brand_meta() const override {
        return {"lingkong",
                "翎控 LingKong",
                "MS / MF / MHF / MG · V2.36 & V2.40",
                "CAN 2.0",
                "/org/wispcan/canopy/brands/lingkong.png",
                "canopy-motor-symbolic",
                "LK",
                true};
    }
    DeviceBindForm* create_bind_form(CanopySession& s, std::function<void()> close) const override {
        return Gtk::make_managed<LingKongBindForm>(s, std::move(close));
    }
    DeviceCardBase* create_card(CanopySession& s, const DeviceInstanceSnapshot& d) const override {
        return Gtk::make_managed<LingKongCard>(s, d);
    }
    DeviceDetailPanelBase* create_detail_panel(CanopySession& s,
                                               const DeviceInstanceSnapshot& d) const override {
        return make_lingkong_detail_panel(s, d);
    }
};
} // namespace
std::shared_ptr<const IDeviceUiPlugin> make_lingkong_ui() {
    return std::make_shared<LingKongUi>();
}
} // namespace canopy::ui
