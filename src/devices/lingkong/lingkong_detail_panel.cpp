#include "lingkong_ui.h"
#include "../../ui/widgets.h"
#include <gtkmm/checkbutton.h>
#include <gtkmm/dropdown.h>
#include <gtkmm/expander.h>

namespace canopy::ui {
namespace {
using Protocol = LingKongProtocol;
using Maintenance = LingKongMaintenance;
using lingkong::editing;
constexpr auto vertical = Gtk::Orientation::VERTICAL;

Gtk::Label& line(Gtk::Box& body, const char* css = "canopy-mono") {
    auto& l = label("", css);
    l.set_wrap(true);
    l.set_wrap_mode(Pango::WrapMode::WORD_CHAR);
    body.append(l);
    return l;
}
Gtk::Button& button(Gtk::Box& body, const Glib::ustring& title, std::function<void()> action) {
    auto& b = *Gtk::make_managed<Gtk::Button>(title);
    b.set_hexpand(true);
    b.signal_clicked().connect(std::move(action));
    body.append(b);
    return b;
}
Gtk::Box& row(Gtk::Box& body) {
    auto& r = box(5);
    body.append(r);
    return r;
}
void field(Gtk::Box& body, const char* title, Gtk::Widget& w) {
    auto& r = row(body);
    auto& l = label(title, "canopy-muted");
    l.set_hexpand(true);
    r.append(l);
    r.append(w);
}
std::string version(uint16_t v) {
    return v ? std::format("V{:.2f}", v / 100.) : "—";
}
std::string result(const LingKongState& m) {
    constexpr const char* messages[]{"成功",     "格式错误", "未找到参数", "类型不匹配", "只读",
                                     "超出范围", "保存失败", "设备忙",     "失败",       "超时"};
    if (m.pending)
        return std::format("排队中: {} 项", m.pending);
    if (!m.last_command)
        return "等待命令";
    unsigned code = unsigned(m.last_status);
    return std::format("上次命令 0x{:02X}: {}", m.last_command,
                       code < std::size(messages) ? messages[code] : "未知错误");
}

// Both runtime selectors and legacy PID registers carry the three gains in one frame.
// Keep a local draft across focus changes; snapshots only replace it on new readback.
class Editor final : public Gtk::Box {
    Gtk::DropDown* choice_{};
    std::array<Gtk::SpinButton*, 3> input_{};
    Gtk::Label* display_{};
    Gtk::Box* values_{};
    Gtk::Button* write_{};
    std::optional<double> last_;
    lk::Pid last_pid_{};

public:
    Editor(const std::string& name, const std::string& title, const char* action, bool pid, double lo,
           double hi, bool enumeration = false)
        : Gtk::Box(vertical, 3) {
        auto& heading = row(*this);
        auto& l = label(title, "canopy-muted");
        expand(l);
        l.set_tooltip_text(title);
        heading.append(l);
        if (!action) {
            display_ = &line(*this);
            display_->set_name(name);
            return;
        }
        values_ = &row(*this);
        auto& parent = pid ? heading : *values_;
        if (enumeration) {
            std::vector<Glib::ustring> choices;
            for (int i = 0; i <= hi; ++i)
                choices.emplace_back(std::to_string(i));
            choice_ = Gtk::make_managed<Gtk::DropDown>(choices);
            choice_->set_hexpand(true);
            choice_->set_name(name);
            values_->append(*choice_);
        } else {
            constexpr const char* gains[]{"Kp", "Ki", "Kd"};
            for (int i = 0; i < (pid ? 3 : 1); ++i) {
                auto& spin = *Gtk::make_managed<Gtk::SpinButton>();
                numeric(spin, lo, hi, 1, 0, std::max(lo, 0.));
                spin.set_width_chars(pid ? 4 : 10);
                spin.set_max_width_chars(pid ? 4 : 12);
                spin.set_hexpand(true);
                spin.set_name(pid ? name + "-" + gains[i] : name);
                if (pid)
                    spin.set_tooltip_text(gains[i]);
                values_->append(spin);
                input_[i] = &spin;
            }
        }
        write_ = Gtk::make_managed<Gtk::Button>(action);
        write_->set_name(name + "-write");
        parent.append(*write_);
    }
    void on_write(std::function<void()> fn) { write_->signal_clicked().connect(std::move(fn)); }
    int32_t value() const {
        return choice_ ? int32_t(choice_->get_selected()) : input_[0]->get_value_as_int();
    }
    lk::Pid gains() const {
        auto gain = [&](int i) { return uint16_t(input_[i]->get_value_as_int()); };
        return {gain(0), gain(1), gain(2)};
    }
    void sync(bool valid, double v, lk::Pid pid, std::string_view unit = {}) {
        if (display_) {
            text(*display_, valid ? std::format("{:.9g} {}", v, unit) : "—");
            return;
        }
        values_->set_sensitive(valid);
        write_->set_sensitive(valid);
        if (!valid) {
            last_.reset();
            return;
        }
        if (editing(*values_))
            return;
        bool grouped = input_[1] != nullptr;
        if (last_ != v || last_pid_ != pid) {
            if (choice_)
                choice_->set_selected(unsigned(v));
            else if (grouped) {
                input_[0]->set_value(pid.kp);
                input_[1]->set_value(pid.ki);
                input_[2]->set_value(pid.kd);
            } else
                input_[0]->set_value(v);
            last_ = v;
            last_pid_ = pid;
        }
        style(*write_, "canopy-dirty", grouped ? gains() != pid : value() != v);
    }
};

class LingKongDetailPanel final : public DeviceDetailPanelBase {
    CanopySession& session_;
    uint64_t id_;
    bool ms_, idle_{}, rejected_{};
    Protocol proto_{Protocol::Auto};
    Gtk::Label driver_, motor_, versions_, protocol_, scale_, power_, fault_, phases_, preview_, status_,
        calibration_, encoder_;
    Gtk::Box quick_{vertical, 5}, brake_, local_{vertical, 6}, runtime_{vertical, 7}, params_{vertical, 7},
        groups_{vertical, 6}, maintenance_{vertical, 6}, modern_{vertical, 5};
    Gtk::Expander service_{"校准与高危维护"};
    Gtk::CheckButton manual_{"手动减速比 R"}, unlock_{"解锁高危编码器恢复 (0x4A)"};
    Gtk::SpinButton period_, gear_, kt_, soft_;
    Gtk::DropDown counts_{std::vector<Glib::ustring>{"65536", "32768", "16384"}};
    Gtk::Button *reset_{}, *align_{}, *linearize_{}, *raw_{}, *apply_{};
    std::array<Editor*, 39> selectors_{};
    std::array<Editor*, 256> rows_{};
    Gtk::Box flash_prompt_{vertical, 5}, service_prompt_{vertical, 5};
    std::optional<LingKongCommand> pending_;
    std::string calibration_state_{"未校准"};
    void section(Gtk::Box& body, const char* title) {
        body.add_css_class("canopy-detail-section");
        body.append(label(title, "canopy-heading"));
        append(body);
    }
    void cancel() {
        pending_.reset();
        flash_prompt_.hide();
        service_prompt_.hide();
    }
    void send(LingKongCommand cmd) {
        cancel();
        rejected_ = !session_.send_device_command(id_, std::move(cmd));
    }
    void prompt(Gtk::Box& parent, Gtk::Box& pane) {
        pane.add_css_class("canopy-banner-warn");
        line(pane, "canopy-heading");
        auto& warning = label("请确保空载、固定外壳并准备独立断电");
        warning.set_wrap(true);
        pane.append(warning);
        auto& actions = row(pane);
        button(actions, "取消", [this] { cancel(); });
        button(actions, "确认执行", [this] {
            if (!pending_ || !idle_)
                return;
            auto cmd = *pending_;
            if (auto m = std::get_if<Maintenance>(&cmd); m && *m == Maintenance::ResetEncoder) {
                if (!unlock_.get_active() || proto_ != Protocol::V240)
                    return;
                unlock_.set_active(false);
            }
            send(cmd);
        }).add_css_class("canopy-estop");
        pane.hide();
        parent.append(pane);
    }
    Gtk::Button& risky(Gtk::Box& body, const char* title, LingKongCommand cmd, Gtk::Box& pane) {
        return button(body, title, [this, title, cmd, &pane] {
            cancel();
            pending_ = cmd;
            text(dynamic_cast<Gtk::Label&>(*pane.get_first_child()), std::format("确认{}？", title));
            pane.show();
        });
    }
    Gtk::Button& action(Gtk::Box& body, const char* title, LingKongCommand cmd) {
        return button(body, title, [this, cmd] { send(cmd); });
    }
    void diagnostics() {
        auto& info = box(6, vertical);
        section(info, "设备信息与状态诊断");
        for (auto w : {&driver_, &motor_, &versions_, &protocol_, &scale_, &power_, &fault_, &phases_}) {
            w->set_xalign(0);
            w->set_wrap(true);
            w->set_wrap_mode(Pango::WrapMode::WORD_CHAR);
            w->add_css_class("canopy-mono");
        }
        field(info, "驱动型号", driver_);
        field(info, "电机型号", motor_);
        field(info, "协议版本", protocol_);
        for (auto w : {&versions_, &scale_, &power_, &fault_})
            info.append(*w);
        if (!ms_) {
            info.append(phases_);
            action(quick_, "读取三相 (0x9D)", Maintenance::ReadPhases);
        }
        auto& tools = row(quick_);
        action(tools, "同步基础信息", LingKongSyncEssentials{});
        action(tools, "清除故障 (0x9B)", LingKongClearFaults{});
        info.append(quick_);
        brake_.set_spacing(5);
        action(brake_, "释放抱闸", LingKongBrake{1});
        action(brake_, "吸合抱闸", LingKongBrake{0});
        info.append(brake_);
    }
    void local_config(const LingKongConfig& c) {
        section(local_, "本地驱动配置");
        for (auto w : {&period_, &gear_, &kt_, &soft_}) {
            w->set_width_chars(9);
            w->set_max_width_chars(12);
        }
        numeric(period_, 1000, 50000, 1000, 0, c.control_period_us);
        period_.set_name("lk-period");
        field(local_, "控制频率 · 周期 (µs)", period_);
        auto& r = row(local_);
        manual_.set_active(c.manual_gear_ratio.has_value());
        manual_.set_hexpand(true);
        r.append(manual_);
        numeric(gear_, 1. / 65535, 65535, .1, 6, c.manual_gear_ratio.value_or(1));
        gear_.set_sensitive(manual_.get_active());
        manual_.signal_toggled().connect([this] { gear_.set_sensitive(manual_.get_active()); });
        r.append(gear_);
        numeric(kt_, 0, 1e5, .001, 3, c.kt_nm_per_a);
        numeric(soft_, 1, 2048, 1, 0, c.soft_limit_lsb);
        if (!ms_) {
            field(local_, "Kt (N·m/A)", kt_);
            field(local_, "电流软限幅 (LSB)", soft_);
        }
        counts_.set_selected(c.encoder_cpr == 16384 ? 2 : c.encoder_cpr == 32768 ? 1 : 0);
        field(local_, "编码器每圈计数", counts_);
        preview_.add_css_class("canopy-muted");
        local_.append(preview_);
        apply_ = &button(local_, "应用本地配置", [this] {
            LingKongConfig cfg;
            cfg.control_period_us = period_.get_value_as_int();
            cfg.encoder_cpr = lingkong::counts[counts_.get_selected()];
            cfg.kt_nm_per_a = kt_.get_value();
            cfg.soft_limit_lsb = soft_.get_value_as_int();
            if (manual_.get_active())
                cfg.manual_gear_ratio = gear_.get_value();
            send(cfg);
        });
    }
    void runtime() {
        section(runtime_, "运行时控制参数");
        runtime_.append(label("0xC0 / 0xC1 · RAM 即时生效", "canopy-muted"));
        action(runtime_, "读取运行参数", LingKongSyncEssentials{});
        constexpr const char* names[]{"角度环 PID",          "速度环 PID",         "电流环 PID",
                                      "扭矩/功率限制 (LSB)", "速度限制 (0.01°/s)", "角度限制 (0.01°)",
                                      "电流斜率 (LSB/s)",    "速度斜率 (°/s²)"};
        for (size_t i = 0; i < lk::selectors.size(); ++i) {
            auto sel = lk::selectors[i];
            if (sel == 12 && ms_)
                continue;
            bool pid = sel <= 12;
            auto title = std::format("{}  {}{}", sel, names[i], pid ? " · Kp / Ki / Kd" : "");
            auto* editor = Gtk::make_managed<Editor>(std::format("lk-runtime-{}", sel), title, "写入", pid,
                                                     pid         ? 0
                                                     : sel == 30 ? INT16_MIN
                                                                 : INT32_MIN,
                                                     pid         ? 2000
                                                     : sel == 30 ? INT16_MAX
                                                                 : INT32_MAX);
            editor->on_write([this, sel, editor] {
                lk::Runtime v{sel};
                if (sel <= 12)
                    v.pid = editor->gains();
                else
                    v.limit = editor->value();
                send(LingKongWriteRuntime{v});
            });
            selectors_[sel] = editor;
            runtime_.append(*editor);
        }
    }
    void persistent() {
        auto& section_body = box(6, vertical);
        section(section_body, "持久化参数");
        section_body.append(label("0x40 / 0x42 / 0x44 · 先读取，再写 RAM", "canopy-muted"));
        status_.set_xalign(0);
        section_body.append(status_);
        section_body.append(params_);
        auto& tools = row(params_);
        action(tools, "全部读取", LingKongReadAllParams{});
        risky(tools, "保存到 Flash", LingKongSaveFlash{}, flash_prompt_);
        risky(tools, "重启设备", Maintenance::Reboot, flash_prompt_);
        prompt(params_, flash_prompt_);
        params_.append(groups_);
    }
    void rebuild(Protocol p) {
        cancel();
        unlock_.set_active(false);
        proto_ = p;
        rows_.fill(nullptr);
        while (auto* child = groups_.get_first_child())
            groups_.remove(*child);
        if (p == Protocol::Auto)
            return;
        bool legacy = p == Protocol::V236;
        constexpr const char* modern[]{"通信与基本配置 (0x0000~0x0023)", "保护参数 (0x0028~0x0043, 0x00B2)",
                                       "泄放电阻与抱闸 (0x004B~0x0052)", "PID 与运动限幅 (0x0073~0x0094)",
                                       "采样比例与标定信息 (只读/高级)"};
        constexpr const char* old[]{"通信与限幅 (0x0A~0xEC)", "三环 PID (0xA0/A4/A8)"};
        std::array<Gtk::Box*, 5> lists{};
        for (size_t i = 0; i < (legacy ? std::size(old) : std::size(modern)); ++i) {
            auto* expander = Gtk::make_managed<Gtk::Expander>(legacy ? old[i] : modern[i]);
            lists[i] = &box(8, vertical);
            expander->set_child(*lists[i]);
            groups_.append(*expander);
        }
        for (auto& m : lk::parameters(p)) {
            auto id = m.id;
            bool pid = m.type == lk::Type::Pid;
            int group = legacy                     ? int(pid)
                        : id <= 0x23               ? 0
                        : id <= 0x43 || id == 0xb2 ? 1
                        : id <= 0x52               ? 2
                        : id <= 0x94               ? 3
                                                   : 4;
            auto title =
                std::format("0x{:0{}X}  {} {}", id, legacy ? 2 : 4, m.name, pid ? "· Kp / Ki / Kd" : m.unit);
            bool choices = m.type == lk::Type::U8 && m.min == 0 && m.max <= 10;
            auto* e = Gtk::make_managed<Editor>(std::string(m.name), title, m.writable ? "写 RAM" : nullptr,
                                                pid, m.min, ms_ && id == 0xe0 ? 850 : m.max, choices);
            if (m.writable)
                e->on_write([this, e, id, pid] {
                    LingKongWriteParam cmd{id};
                    if (pid)
                        cmd.pid = e->gains();
                    else
                        cmd.raw = uint32_t(e->value());
                    send(cmd);
                });
            lists[group]->append(*e);
            rows_[id] = e;
        }
    }
    void service() {
        service_.add_css_class("canopy-detail-section");
        service_.set_child(maintenance_);
        append(service_);
        auto& safe = row(maintenance_);
        action(safe, "设 RAM 零点 (0x95)", Maintenance::RamZero);
        action(safe, "清除多圈 (0x93)", Maintenance::ClearTurns);
        auto& read = row(maintenance_);
        action(read, "读单圈角度 (0x94)", Maintenance::ReadSingle);
        action(read, "读编码器 (0x90)", LingKongReadEncoder{0});
        raw_ = &action(maintenance_, "读原始编码器 (0x90)", LingKongReadEncoder{1});
        for (auto w : {&encoder_, &calibration_}) {
            w->set_wrap(true);
            w->set_xalign(0);
            w->add_css_class("canopy-mono");
            maintenance_.append(*w);
        }
        risky(maintenance_, "保存编码器零偏到 ROM (0x19)", Maintenance::SaveZero, service_prompt_);
        align_ = &risky(maintenance_, "电机-编码器对齐 (0x18)", Maintenance::Align, service_prompt_);
        linearize_ = &risky(modern_, "编码器线性化 (0x1B)", Maintenance::Linearize, service_prompt_);
        risky(modern_, "双编码器关联对齐 (0x20)", Maintenance::Realign, service_prompt_);
        risky(modern_, "恢复默认设置 (0x48)", Maintenance::ResetSettings, service_prompt_);
        modern_.append(unlock_);
        reset_ = &risky(modern_, "恢复默认编码器参数 (0x4A)", Maintenance::ResetEncoder, service_prompt_);
        reset_->set_sensitive(false);
        unlock_.signal_toggled().connect([this] {
            cancel();
            reset_->set_sensitive(unlock_.get_active());
        });
        maintenance_.append(modern_);
        prompt(maintenance_, service_prompt_);
        service_.property_expanded().signal_changed().connect([this] {
            cancel();
            unlock_.set_active(false);
        });
    }
    void show_status(const LingKongState& m) {
        text(driver_, m.driver_name.empty() ? "—" : m.driver_name);
        text(motor_, m.motor_name.empty() ? "—" : m.motor_name);
        text(protocol_, proto_ == Protocol::Auto ? "自动探测中" : lingkong::protocol_name(proto_));
        text(versions_, std::format("硬件 {} · 电机 {} · 固件 {}", version(m.hw_version),
                                    version(m.motor_version), version(m.fw_version)));
        text(scale_, std::format("电流比例 {:.6g} A/LSB · R {:.6g}", m.i_scale_a_per_lsb, m.gear_ratio));
        constexpr const char* states[]{"INIT", "ERR", "OFF", "ON", "CAL"};
        unsigned state = unsigned(m.state1.state);
        text(power_, std::format("状态 {} · 母线 {:.2f} V / {:+.2f} A",
                                 state < std::size(states) ? states[state] : "—", m.state1.voltage,
                                 m.state1.current));
        text(fault_, std::format("故障码 0x{:03X}  {}", m.state1.errors, m.fault_text));
        style(fault_, "canopy-error-text", m.faulted);
        auto i = m.i_scale_a_per_lsb;
        text(phases_, std::format("Ia / Ib / Ic  {:+.2f} / {:+.2f} / {:+.2f} A", m.state3.ia * i,
                                  m.state3.ib * i, m.state3.ic * i));
        auto& enc = m.encoder;
        text(encoder_, std::format("单圈 {:.2f}°\n校正 / 原始 / 零偏  {} / {} / {}",
                                   m.single_angle_001deg * .01, enc.corrected, enc.raw, enc.offset));
        auto& c = m.calibration;
        if (m.last_command == 0x18 || m.last_command == 0x1b || m.last_command == 0x20)
            calibration_state_ = m.last_status == lk::Status::Timeout ? "超时"
                                 : c.done                             ? "完成"
                                 : c.busy                             ? "忙"
                                                                      : "失败";
        else if (c.done || c.busy)
            calibration_state_ = c.done ? "完成" : "忙";
        else if (m.rebooting || proto_ == Protocol::Auto)
            calibration_state_ = "未校准";
        text(calibration_,
             std::format("校准：{} · 相序 {} · 值 {} · 比例 {}",
                         m.calibrating ? "进行中" : calibration_state_, c.phase_seq, c.value, c.ratio));
        bool err = rejected_ || (!m.pending && m.last_status != lk::Status::Ok);
        style(status_, "canopy-banner-err", err);
        style(status_, "canopy-banner-info", !err);
        text(status_, rejected_ ? "命令未执行，请检查设备状态或参数范围" : result(m));
    }

public:
    LingKongDetailPanel(CanopySession& s, const DeviceInstanceSnapshot& dev)
        : DeviceDetailPanelBase(vertical, 10), session_(s), id_(dev.instance_id) {
        set_margin(12);
        set_valign(Gtk::Align::START);
        add_css_class("canopy-lk-panel");
        auto& m = *std::static_pointer_cast<const LingKongState>(dev.state);
        ms_ = m.binding.series == LingKongSeries::Ms;
        diagnostics();
        local_config(m.binding.config);
        runtime();
        persistent();
        service();
        update(s.snapshot(), dev);
    }
    bool supports_offline_edits() const override { return true; }
    void update(const SessionSnapshot& snap, const DeviceInstanceSnapshot& dev) override {
        auto& m = *std::static_pointer_cast<const LingKongState>(dev.state);
        if (proto_ != m.detected_protocol)
            rebuild(m.detected_protocol);
        bool ready = can_send(snap) && !m.rebooting && !m.calibrating;
        idle_ = ready && !m.enabled && !m.pending && proto_ != Protocol::Auto;
        if (!idle_) {
            cancel();
            unlock_.set_active(false);
        }
        show_status(m);
        quick_.set_sensitive(idle_);
        brake_.set_visible(m.brake_supported || m.binding.series == LingKongSeries::Mg);
        brake_.set_sensitive(ready && !m.pending && proto_ != Protocol::Auto);
        local_.set_sensitive(!m.enabled && (ready || !snap.connected));
        if (!manual_.get_active() && !editing(gear_))
            gear_.set_value(m.gear_ratio);
        auto& cfg = m.binding.config;
        bool dirty = cfg.control_period_us != period_.get_value() ||
                     cfg.encoder_cpr != lingkong::counts[counts_.get_selected()] ||
                     cfg.kt_nm_per_a != kt_.get_value() || cfg.soft_limit_lsb != soft_.get_value_as_int() ||
                     cfg.manual_gear_ratio.has_value() != manual_.get_active() ||
                     (manual_.get_active() && cfg.manual_gear_ratio != gear_.get_value());
        style(*apply_, "canopy-primary", dirty);
        auto preview = std::format("{:.1f} Hz", 1e6 / period_.get_value());
        if (!ms_)
            preview += std::format(" · 软限幅 ±{:.3f} A", soft_.get_value() * m.i_scale_a_per_lsb);
        text(preview_, preview);
        runtime_.set_sensitive(idle_);
        params_.set_sensitive(idle_);
        for (auto sel : lk::selectors) {
            auto& v = m.runtime[sel];
            if (auto e = selectors_[sel])
                e->sync(v.selector == sel, v.limit, v.pid);
        }
        for (auto& meta : lk::parameters(proto_)) {
            auto& v = m.params[meta.id];
            rows_[meta.id]->sync(v.type != lk::Type::None, v.value(), v.pid, meta.unit);
        }
        maintenance_.set_sensitive(idle_);
        raw_->set_visible(proto_ == Protocol::V240);
        modern_.set_visible(proto_ == Protocol::V240);
        align_->set_sensitive(!m.faulted);
        linearize_->set_sensitive(!m.faulted);
    }
};
} // namespace
DeviceDetailPanelBase* make_lingkong_detail_panel(CanopySession& s, const DeviceInstanceSnapshot& dev) {
    return Gtk::make_managed<LingKongDetailPanel>(s, dev);
}
} // namespace canopy::ui
