#include "robstride_ui.h"
#include <gtkmm/dropdown.h>
#include <gtkmm/expander.h>

namespace canopy::ui {
namespace {
constexpr auto vertical = Gtk::Orientation::VERTICAL;
Gtk::Box& row(Gtk::Box& body) {
    auto& r = box(5);
    body.append(r);
    return r;
}
Gtk::Label& line(Gtk::Box& body, const char* css = "canopy-mono") {
    auto& l = label("", css);
    l.set_wrap(true);
    l.set_wrap_mode(Pango::WrapMode::WORD_CHAR);
    body.append(l);
    return l;
}
void field(Gtk::Box& body, const char* title, Gtk::Widget& w) {
    auto& r = row(body);
    auto& caption = label(title, "canopy-muted");
    caption.set_hexpand(true);
    r.append(caption);
    r.append(w);
}
Gtk::Button& button(Gtk::Box& body, const char* title, std::function<void()> action) {
    auto& b = *Gtk::make_managed<Gtk::Button>(title);
    b.set_hexpand(true);
    b.signal_clicked().connect(std::move(action));
    body.append(b);
    return b;
}

class ParamRow final : public Gtk::Box {
    static constexpr std::array<unsigned, 5> run_modes{0, 1, 2, 3, 5};
    Gtk::SpinButton* spin_{};
    Gtk::DropDown* choice_{};
    Gtk::Label* display_{};
    Gtk::Button* write_{};
    std::optional<double> last_;
    bool mode_{}, cybergear_{};

    double value() const {
        if (spin_)
            return spin_->get_value();
        auto i = choice_->get_selected();
        return mode_ ? (cybergear_ ? i : run_modes.at(i)) : i;
    }

public:
    ParamRow(const rs::ParamMeta& meta, std::function<void(RobStrideWriteParam)> send, bool cybergear = false)
        : Gtk::Box(vertical, 3), mode_(meta.index == 0x7005), cybergear_(cybergear) {
        std::string name(meta.name);
        auto title = std::format("0x{:04X}  {} · {} {}", meta.index, meta.name, meta.label_zh, meta.unit);
        auto& caption = label(title, "canopy-muted");
        expand(caption);
        caption.set_tooltip_text(title);
        append(caption);
        if (!meta.writable) {
            display_ = &line(*this);
            display_->set_name(name);
            return;
        }
        auto& r = row(*this);
        if (meta.type == rs::Type::U8) {
            std::vector<Glib::ustring> labels{"0 关闭", "1 开启"};
            if (mode_) {
                if (cybergear_)
                    labels = {"0 运控", "1 位置", "2 速度", "3 电流"};
                else
                    labels = {"0 运控", "1 位置PP", "2 速度", "3 电流", "5 位置CSP"};
            } else if (meta.index == 0x7029)
                labels = {"0 · [0, 2π)", "1 · [-π, π)"};
            choice_ = Gtk::make_managed<Gtk::DropDown>(labels);
            choice_->set_name(name);
            choice_->set_hexpand(true);
            r.append(*choice_);
        } else {
            spin_ = Gtk::make_managed<Gtk::SpinButton>();
            bool fp = meta.type == rs::Type::F32;
            numeric(*spin_, meta.min, meta.max, fp ? .01 : 1, fp ? 4 : 0, std::clamp(0., meta.min, meta.max));
            spin_->set_width_chars(10);
            spin_->set_max_width_chars(14);
            spin_->set_hexpand(true);
            spin_->set_name(name);
            r.append(*spin_);
        }
        write_ = &button(r, "写 RAM", [this, send, index = meta.index] {
            if (spin_)
                spin_->update();
            send({index, value()});
        });
        write_->set_name(name + "-write");
    }
    void update(const rs::ParamMeta& meta, std::optional<double> readback) {
        if (display_) {
            text(*display_, readback ? std::format("{:.7g} {}", *readback, meta.unit) : "—");
            return;
        }
        set_sensitive(readback.has_value());
        if (!readback) {
            last_.reset();
            return;
        }
        // Preserve an uncommitted draft across snapshot refreshes and focus changes.
        if (!robstride::editing(*this)) {
            if (spin_) {
                double lo, hi;
                spin_->get_range(lo, hi);
                if (lo != meta.min || hi != meta.max)
                    spin_->set_range(meta.min, meta.max);
            }
            if (last_ != readback) {
                if (spin_)
                    spin_->set_value(*readback);
                else
                    choice_->set_selected(mode_ && !cybergear_ && *readback == 5 ? 4 : unsigned(*readback));
                last_ = readback;
            }
        }
        style(*write_, "canopy-dirty", float(value()) != float(*readback));
    }
};

class RobStrideDetailPanel final : public DeviceDetailPanelBase {
    CanopySession& session_;
    uint64_t id_;
    RobStrideBindConfig binding_;
    bool cybergear_{};
    Gtk::Label model_, version_, uid_, mode_state_, power_, faults_, status_, id_error_;
    Gtk::Box quick_{vertical, 5}, local_{vertical, 6}, params_{vertical, 7}, service_{vertical, 7};
    Gtk::SpinButton period_, motor_id_;
    robstride::LimitsEditor limits_;
    std::array<ParamRow*, 0x2f> rows_{};
    Gtk::Expander maintenance_{"通信变更与高危维护"};
    Gtk::DropDown baud_{
        std::vector<Glib::ustring>{"1 · 1 Mbps", "2 · 500 kbps", "3 · 250 kbps", "4 · 125 kbps"}};
    Gtk::DropDown protocol_{
        std::vector<Glib::ustring>{"0 · 私有协议 (默认)", "1 · CANopen", "2 · MIT 标准帧"}};
    Gtk::CheckButton unlock_{"解锁协议切换 (Type 25，断电重启生效)"};
    Gtk::Button *report_{}, *save_{}, *zero_{}, *change_id_{}, *switch_protocol_{};
    Gtk::Box flash_prompt_{vertical, 5}, service_prompt_{vertical, 5};
    std::optional<RobStrideCommand> pending_;
    bool active_report_{}, idle_{}, rejected_{};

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
    void send(RobStrideCommand cmd) {
        cancel();
        rejected_ = !session_.send_device_command(id_, std::move(cmd));
    }
    void prompt(Gtk::Box& body, Gtk::Box& pane) {
        pane.add_css_class("canopy-banner-warn");
        line(pane, "canopy-heading");
        auto& actions = row(pane);
        button(actions, "取消", [this] { cancel(); });
        button(actions, "确认执行", [this] {
            if (!idle_ || !pending_)
                return;
            auto cmd = *pending_;
            if (std::holds_alternative<RobStrideSetProtocol>(cmd)) {
                if (!unlock_.get_active())
                    return cancel();
                unlock_.set_active(false);
            }
            if (std::holds_alternative<RobStrideSetCanId>(cmd) && !validate_id(session_.snapshot()))
                return cancel();
            send(cmd);
        }).add_css_class("canopy-estop");
        pane.hide();
        body.append(pane);
    }
    void confirm(Gtk::Box& pane, const std::string& warning, RobStrideCommand cmd) {
        cancel();
        pending_ = cmd;
        text(dynamic_cast<Gtk::Label&>(*pane.get_first_child()), warning);
        pane.show();
    }
    void diagnostics() {
        auto& info = box(5, vertical);
        section(info, "设备信息与状态诊断");
        for (auto w : {&model_, &version_, &uid_, &mode_state_, &power_, &faults_})
            w->add_css_class("canopy-mono");
        field(info, "型号 · 减速比", model_);
        if (!cybergear_)
            field(info, "固件版本", version_);
        field(info, "MCU UID", uid_);
        uid_.set_selectable(true);
        field(info, "运行状态", mode_state_);
        for (auto w : {&power_, &faults_}) {
            w->set_wrap(true);
            w->set_wrap_mode(Pango::WrapMode::WORD_CHAR);
            w->set_xalign(0);
            info.append(*w);
        }
        auto& tools = row(quick_);
        button(tools, "同步基础信息", [this] { send(RobStrideSyncEssentials{}); });
        button(tools, "清除故障", [this] { send(RobStrideClearFaults{}); });
        info.append(quick_);
        if (!cybergear_)
            report_ = &button(info, "开启主动上报", [this] { send(RobStrideActiveReport{!active_report_}); });
    }
    void local_config() {
        section(local_, "本地驱动与量程配置");
        period_.set_name("rs-period");
        numeric(period_, 1000, 50000, 1000, 0, binding_.config.control_period_us);
        period_.set_width_chars(7);
        field(local_, "控制频率 · 周期 (µs)", period_);
        local_.append(limits_);
        button(local_, "应用本地配置", [this] {
            period_.update();
            send(RobStrideConfig{uint32_t(period_.get_value_as_int()), limits_.value()});
        }).add_css_class("canopy-primary");
    }
    void parameters() {
        auto& body = box(6, vertical);
        section(body, "参数表");
        body.append(label(cybergear_ ? "Type 17 / 18 · 先读取，再写 RAM（断电不保存）"
                                     : "Type 17 / 18 / 22 · 先读取，再写 RAM",
                          "canopy-muted"));
        status_.set_wrap(true);
        status_.set_xalign(0);
        body.append(status_);
        body.append(params_);
        auto& tools = row(params_);
        button(tools, "全部读取", [this] { send(RobStrideReadAllParams{}); });
        if (!cybergear_) {
            save_ = &button(tools, "保存到 Flash", [this] {
                confirm(flash_prompt_, "确认将设备 RAM 参数保存到 Flash？未写入 RAM 的编辑不会保存。",
                        RobStrideSaveParams{});
            });
            prompt(params_, flash_prompt_);
        }
        if (cybergear_) {
            constexpr const char* titles[]{"模式与限幅 (0x7005~0x7018)", "三环 PID 与滤波 (0x7010~0x7020)",
                                           "圈数与遥测参数 (0x7019~0x701D)"};
            std::array<Gtk::Box*, 3> lists{};
            for (size_t i = 0; i < lists.size(); ++i) {
                auto& group = *Gtk::make_managed<Gtk::Expander>(titles[i]);
                lists[i] = &box(8, vertical);
                group.set_child(*lists[i]);
                params_.append(group);
            }
            for (auto& meta : rs::cybergear_parameters(binding_.limits())) {
                auto i = meta.index;
                int group = (!meta.writable || i == 0x701d)                   ? 2
                            : (i >= 0x7010 && i <= 0x7014) || i >= 0x701e     ? 1
                                                                              : 0;
                auto* editor =
                    Gtk::make_managed<ParamRow>(meta, [this](RobStrideWriteParam cmd) { send(cmd); }, true);
                lists[group]->append(*editor);
                rows_[i - 0x7000] = editor;
            }
        } else {
            constexpr const char* titles[]{"模式与限幅 (0x7005~0x7018)", "三环 PID 与滤波 (0x7010~0x7021)",
                                           "轨迹与通信/零点 (0x7022~0x702E)", "只读遥测参数 (0x7019~0x701C)"};
            std::array<Gtk::Box*, 4> lists{};
            for (size_t i = 0; i < lists.size(); ++i) {
                auto& group = *Gtk::make_managed<Gtk::Expander>(titles[i]);
                lists[i] = &box(8, vertical);
                group.set_child(*lists[i]);
                params_.append(group);
            }
            for (auto& meta : rs::parameters(binding_.limits())) {
                auto i = meta.index;
                int group = !meta.writable                                ? 3
                            : i >= 0x7022                                 ? 2
                            : (i >= 0x7010 && i <= 0x7014) || i >= 0x701e ? 1
                                                                          : 0;
                auto* editor =
                    Gtk::make_managed<ParamRow>(meta, [this](RobStrideWriteParam cmd) { send(cmd); }, false);
                lists[group]->append(*editor);
                rows_[i - 0x7000] = editor;
            }
        }
    }
    bool validate_id(const SessionSnapshot& snap) {
        auto next = binding_;
        next.motor_id = motor_id_.get_value_as_int();
        auto error = robstride_binding_error(snap.devices, next, id_);
        text(id_error_, error);
        id_error_.set_visible(!error.empty());
        bool valid = error.empty() && next.motor_id != binding_.motor_id;
        change_id_->set_sensitive(valid);
        return valid;
    }
    void maintenance() {
        maintenance_.add_css_class("canopy-detail-section");
        maintenance_.set_child(service_);
        append(maintenance_);
        zero_ = &button(service_, "设机械零位 (Type 6)", [this] {
            confirm(service_prompt_, "确认将当前位置设为机械零位？请先固定负载。", RobStrideSetZero{});
        });
        service_.append(label("修改电机 CAN ID (Type 7)", "canopy-muted"));
        auto& address = row(service_);
        numeric(motor_id_, 1, 253, 1, 0, binding_.motor_id);
        motor_id_.set_name("rs-new-id");
        address.append(motor_id_);
        change_id_ = &button(address, "修改 CAN ID", [this] {
            motor_id_.update();
            if (!validate_id(session_.snapshot()))
                return;
            auto id = uint8_t(motor_id_.get_value_as_int());
            confirm(service_prompt_,
                    std::format("确认将电机 #{} 的 CAN ID 改为 #{}？", binding_.motor_id, id),
                    RobStrideSetCanId{id});
        });
        id_error_.add_css_class("canopy-error-text");
        service_.append(id_error_);
        motor_id_.signal_value_changed().connect([this] {
            cancel();
            validate_id(session_.snapshot());
        });
        service_.append(label(cybergear_ ? "修改波特率 (Type 22 · 固件 ≥ 1.2.1.5)" : "修改波特率 (Type 23)",
                              "canopy-muted"));
        auto& bus = row(service_);
        bus.append(baud_);
        button(bus, "修改波特率", [this] {
            constexpr int rates[]{1000, 500, 250, 125};
            auto i = baud_.get_selected();
            auto msg =
                cybergear_
                    ? std::format("确认改为 {} kbps？（仅固件 ≥ 1.2.1.5 支持，断电重启生效；请同步调整适配器波特率）",
                                  rates[i])
                    : std::format("确认改为 {} kbps？请同步调整适配器波特率，否则将失去通信。", rates[i]);
            confirm(service_prompt_, msg, RobStrideSetBaudrate{uint8_t(i + 1)});
        });
        if (!cybergear_) {
            service_.append(unlock_);
            service_.append(protocol_);
            switch_protocol_ = &button(service_, "切换通信协议 (Type 25)", [this] {
                if (!unlock_.get_active())
                    return;
                constexpr const char* names[]{"私有协议", "CANopen", "MIT 标准帧"};
                auto i = protocol_.get_selected();
                confirm(service_prompt_,
                        std::format("确认切换至{}？断电重启生效。切换后当前驱动可能无法再连接电机。", names[i]),
                        RobStrideSetProtocol{uint8_t(i)});
            });
            switch_protocol_->set_sensitive(false);
            unlock_.signal_toggled().connect([this] {
                cancel();
                switch_protocol_->set_sensitive(unlock_.get_active());
            });
            protocol_.property_selected().signal_changed().connect(
                sigc::mem_fun(*this, &RobStrideDetailPanel::cancel));
        }
        baud_.property_selected().signal_changed().connect(
            sigc::mem_fun(*this, &RobStrideDetailPanel::cancel));
        prompt(service_, service_prompt_);
        maintenance_.property_expanded().signal_changed().connect([this] {
            cancel();
            if (switch_protocol_)
                unlock_.set_active(false);
        });
    }
    void show_status(const RobStrideState& m) {
        auto preset = rs::preset(m.binding.model);
        text(model_, std::format("{} · {}:1", preset.name, preset.gear_ratio));
        text(version_, m.fw_version.empty() ? "—" : m.fw_version);
        text(uid_, m.uid == std::array<uint8_t, 8>{} ? "—" : robstride::uid(m.uid));
        constexpr const char* states[]{"Reset (0)", "Cali (1)", "Motor (2)"};
        text(mode_state_, m.mode_state < std::size(states) ? states[m.mode_state] : "—");
        text(power_,
             std::format("VBUS {} · 滤波 Iq {}", m.params[0x1c] ? std::format("{:.1f} V", m.vbus) : "—",
                         m.params[0x1a] ? std::format("{:+.3f} A", m.iq) : "—"));
        text(faults_, std::format("故障 0x{:02X} / 0x{:08X} · 警告 0x{:08X} {}", m.fault6, m.fault_mask_32,
                                  m.warning_mask_32, m.fault_text));
        style(faults_, "canopy-error-text", m.faulted);
        bool err = rejected_ || (!m.pending && m.last_status != RobStrideStatus::Ok);
        style(status_, "canopy-banner-err", err);
        style(status_, "canopy-banner-info", !err);
        text(status_, rejected_   ? "命令未执行，请检查状态与参数范围"
                      : m.pending ? std::format("处理中 · 剩余 {} 项", m.pending)
                      : m.last_status == RobStrideStatus::Timeout ? "命令超时"
                      : m.last_status == RobStrideStatus::Failed  ? "命令失败"
                      : m.synced                                  ? "上次命令成功"
                                                                  : "未同步");
    }

public:
    RobStrideDetailPanel(CanopySession& s, const DeviceInstanceSnapshot& dev)
        : DeviceDetailPanelBase(vertical, 10), session_(s), id_(dev.instance_id),
          binding_(std::static_pointer_cast<const RobStrideState>(dev.state)->binding),
          cybergear_(dev.family_id == "cybergear" || rs::is_cybergear(binding_.model)), limits_(binding_) {
        set_margin(12);
        set_valign(Gtk::Align::START);
        add_css_class("canopy-rs-panel");
        diagnostics();
        local_config();
        parameters();
        maintenance();
        update(s.snapshot(), dev);
    }
    bool supports_offline_edits() const override { return true; }
    void update(const SessionSnapshot& snap, const DeviceInstanceSnapshot& dev) override {
        auto& m = *std::static_pointer_cast<const RobStrideState>(dev.state);
        binding_ = m.binding;
        bool ready = can_send(snap) && !m.pending;
        idle_ = ready && !m.enabled;
        bool maintenance_ready = idle_ && m.synced && !m.faulted;
        if (!maintenance_ready) {
            cancel();
            if (switch_protocol_)
                unlock_.set_active(false);
        }
        show_status(m);
        quick_.set_sensitive(idle_);
        active_report_ = m.active_report;
        if (report_) {
            auto action = active_report_ ? "关闭主动上报" : "开启主动上报";
            if (report_->get_label() != action)
                report_->set_label(action);
            report_->set_sensitive(ready);
        }
        local_.set_sensitive(!m.enabled && (ready || !snap.connected));
        params_.set_sensitive(idle_);
        if (save_)
            save_->set_sensitive(maintenance_ready);
        if (cybergear_) {
            for (auto& meta : rs::cybergear_parameters(m.binding.limits())) {
                auto i = meta.index - 0x7000;
                if (rows_[i])
                    rows_[i]->update(meta, m.params[i]);
            }
        } else {
            for (auto& meta : rs::parameters(m.binding.limits())) {
                auto i = meta.index - 0x7000;
                if (rows_[i])
                    rows_[i]->update(meta, m.params[i]);
            }
        }
        service_.set_sensitive(maintenance_ready);
        robstride::update_zero(*zero_, m, idle_, cybergear_);
        validate_id(snap);
    }
};
} // namespace
DeviceDetailPanelBase* make_robstride_detail_panel(CanopySession& s, const DeviceInstanceSnapshot& dev) {
    return Gtk::make_managed<RobStrideDetailPanel>(s, dev);
}
} // namespace canopy::ui
