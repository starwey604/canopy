#include "cubemars_ui.h"
#include <gtkmm/dropdown.h>
#include <gtkmm/expander.h>

namespace canopy::ui {
namespace {
using Proto = CubeMarsProtocol;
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

unsigned proto_to_idx(Proto p) {
    switch (p) {
    case Proto::V4: return 0;
    case Proto::V3: return 1;
    case Proto::V2: return 2;
    }
    return 0;
}
Proto idx_to_proto(unsigned idx) {
    switch (idx) {
    case 0: return Proto::V4;
    case 1: return Proto::V3;
    default: return Proto::V2;
    }
}

class V4ParamRow final : public Gtk::Box {
    static constexpr std::array<uint32_t, 7> baud_codes{0, 1, 2, 3, 8, 9, 10};
    uint8_t addr_{};
    Gtk::SpinButton* spin_{};
    Gtk::DropDown* choice_{};
    Gtk::Button* write_{};
    std::optional<uint32_t> last_;

    uint32_t current_value() const {
        if (spin_)
            return uint32_t(spin_->get_value_as_int());
        auto i = choice_->get_selected();
        if (addr_ == 0x02)
            return baud_codes.at(i);
        return uint32_t(i);
    }

public:
    V4ParamRow(const cm::V4ParamMeta& meta, std::function<void(CubeMarsWriteParam)> send)
        : Gtk::Box(vertical, 3), addr_(meta.addr) {
        std::string name(meta.name);
        auto title = std::format("0x{:02X}  {} · {} ({})", meta.addr, meta.name, meta.label_zh, meta.hint);
        auto& caption = label(title, "canopy-muted");
        expand(caption);
        caption.set_tooltip_text(title);
        append(caption);
        auto& r = row(*this);
        if (meta.addr == 0x01) {
            choice_ = Gtk::make_managed<Gtk::DropDown>(
                std::vector<Glib::ustring>{"0 · 周期回报", "1 · 问答模式"});
            choice_->set_name(name);
            choice_->set_hexpand(true);
            r.append(*choice_);
        } else if (meta.addr == 0x02) {
            choice_ = Gtk::make_managed<Gtk::DropDown>(std::vector<Glib::ustring>{
                "0 · 125 kbps", "1 · 250 kbps", "2 · 500 kbps", "3 · 1 Mbps", "8 · 2 Mbps (CAN FD)",
                "9 · 4 Mbps (CAN FD)", "10 · 5 Mbps (CAN FD)"});
            choice_->set_name(name);
            choice_->set_hexpand(true);
            r.append(*choice_);
        } else {
            spin_ = Gtk::make_managed<Gtk::SpinButton>();
            numeric(*spin_, double(meta.min), double(meta.max), 1.0, 0, double(meta.min));
            spin_->set_width_chars(10);
            spin_->set_max_width_chars(14);
            spin_->set_hexpand(true);
            spin_->set_name(name);
            r.append(*spin_);
        }
        write_ = &button(r, "写 RAM", [this, send, addr = meta.addr] {
            if (spin_)
                spin_->update();
            send({addr, current_value()});
        });
        write_->set_name(name + "-write");
    }

    void update(std::optional<uint32_t> readback) {
        if (!readback) {
            last_.reset();
            style(*write_, "canopy-dirty", false);
            return;
        }
        if (!cubemars::editing(*this) && last_ != readback) {
            if (spin_) {
                spin_->set_value(double(*readback));
            } else if (addr_ == 0x02) {
                auto it = std::ranges::find(baud_codes, *readback);
                if (it != baud_codes.end())
                    choice_->set_selected(unsigned(it - baud_codes.begin()));
            } else if (*readback <= 1) {
                choice_->set_selected(*readback);
            }
            last_ = readback;
        }
        style(*write_, "canopy-dirty", current_value() != *readback);
    }
};

class CubeMarsDetailPanel final : public DeviceDetailPanelBase {
    CanopySession& session_;
    uint64_t id_;
    CubeMarsBindConfig binding_;
    Gtk::Label spec_, proto_label_, fb_format_, power_, faults_, status_;
    Gtk::Box quick_{vertical, 5}, local_{vertical, 6};
    Gtk::Box v4_box_{vertical, 6}, v4_params_{vertical, 7}, v3_box_{vertical, 6}, service_{vertical, 7};
    Gtk::DropDown proto_choice_{std::vector<Glib::ustring>{
        "V4 · CAN FD / 通用参数", "V3 · AK 3.0 扩展帧", "V2 · AK 2.0 伺服 / 标准 MIT"}};
    Gtk::SpinButton period_;
    cubemars::LimitsEditor limits_;
    std::array<V4ParamRow*, 0x11> v4_rows_{};
    Gtk::CheckButton v3_pos_2a_{"启用 0x2A 4 字节高精度位置帧 (bit15)"};
    Gtk::CheckButton v3_single_turn_{"单圈模式 0~360° (bit14)"};
    Gtk::Button *query_{}, *v4_save_{}, *v3_apply_{};
    Gtk::Expander maintenance_{"高危维护与零点"};
    Gtk::Box flash_prompt_{vertical, 5}, v3_prompt_{vertical, 5}, service_prompt_{vertical, 5};
    std::optional<CubeMarsCommand> pending_;
    bool idle_{}, rejected_{};

    void section(Gtk::Box& body, const char* title) {
        body.add_css_class("canopy-detail-section");
        body.append(label(title, "canopy-heading"));
        append(body);
    }

    void cancel() {
        pending_.reset();
        flash_prompt_.hide();
        v3_prompt_.hide();
        service_prompt_.hide();
    }

    void send(CubeMarsCommand cmd) {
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
            send(*pending_);
        }).add_css_class("canopy-estop");
        pane.hide();
        body.append(pane);
    }

    void confirm(Gtk::Box& pane, const std::string& warning, CubeMarsCommand cmd) {
        cancel();
        pending_ = std::move(cmd);
        text(dynamic_cast<Gtk::Label&>(*pane.get_first_child()), warning);
        pane.show();
    }

    void diagnostics() {
        auto& info = box(5, vertical);
        section(info, "设备信息与状态诊断");
        for (auto w : {&spec_, &proto_label_, &fb_format_, &power_, &faults_})
            w->add_css_class("canopy-mono");
        field(info, "型号 · 规格", spec_);
        field(info, "协议版本", proto_label_);
        field(info, "反馈格式", fb_format_);
        for (auto w : {&power_, &faults_}) {
            w->set_wrap(true);
            w->set_wrap_mode(Pango::WrapMode::WORD_CHAR);
            w->set_xalign(0);
            info.append(*w);
        }
        query_ = &button(quick_, "查询当前状态 (0x0F)", [this] { send(CubeMarsQueryState{}); });
        info.append(quick_);
    }

    void local_config() {
        section(local_, "本地驱动与量程配置");
        proto_choice_.set_name("cm-proto");
        proto_choice_.set_selected(proto_to_idx(binding_.config.protocol));
        field(local_, "协议版本", proto_choice_);
        period_.set_name("cm-period");
        numeric(period_, 1000, 50000, 1000, 0, binding_.config.control_period_us);
        period_.set_width_chars(7);
        field(local_, "控制周期 (µs)", period_);
        local_.append(limits_);
        button(local_, "应用本地配置", [this] {
            period_.update();
            send(CubeMarsConfig{uint32_t(period_.get_value_as_int()),
                                idx_to_proto(proto_choice_.get_selected()), limits_.value()});
        }).add_css_class("canopy-primary");
    }

    void v4_section() {
        section(v4_box_, "V4 CAN 参数表 (0x10)");
        v4_box_.append(label("0xA0 读取 · 0xA1 写 RAM · 0xAA 保存到 Flash", "canopy-muted"));
        status_.set_wrap(true);
        status_.set_xalign(0);
        v4_box_.append(status_);
        v4_box_.append(v4_params_);
        auto& tools = row(v4_params_);
        button(tools, "全部读取", [this] { send(CubeMarsReadAllParams{}); });
        v4_save_ = &button(tools, "保存到 Flash", [this] {
            confirm(flash_prompt_, "确认发送 0xAA 将 V4 RAM 参数写入 Flash？请勿频繁保存。",
                    CubeMarsSaveParams{});
        });
        prompt(v4_params_, flash_prompt_);
        auto& group = *Gtk::make_managed<Gtk::Expander>("通信与 CAN FD 寄存器 (0x00~0x10)");
        auto& list = box(8, vertical);
        group.set_child(list);
        v4_params_.append(group);
        for (auto& meta : cm::v4_parameters()) {
            auto* editor =
                Gtk::make_managed<V4ParamRow>(meta, [this](CubeMarsWriteParam cmd) { send(cmd); });
            list.append(*editor);
            v4_rows_[meta.addr] = editor;
        }
    }

    void v3_section() {
        section(v3_box_, "V3 反馈报文设置 (0x10)");
        v3_box_.append(label("V3 固件的 0x10 指令直接写入 Flash；完整 CAN 参数读写需升级至 V4 固件",
                             "canopy-muted"));
        v3_pos_2a_.set_name("cm-v3-2a");
        v3_single_turn_.set_name("cm-v3-single");
        v3_box_.append(v3_pos_2a_);
        v3_box_.append(v3_single_turn_);
        v3_apply_ = &button(v3_box_, "写入反馈设置 (写 Flash)", [this] {
            uint16_t mask = (v3_pos_2a_.get_active() ? 0x8000u : 0u) |
                            (v3_single_turn_.get_active() ? 0x4000u : 0u);
            confirm(v3_prompt_,
                    std::format("确认向 V3 电机发送 0x10 反馈掩码 0x{:04X}？（直接写入 Flash，请勿频繁操作）",
                                mask),
                    CubeMarsSetV3Frame{mask});
        });
        prompt(v3_box_, v3_prompt_);
    }

    void maintenance() {
        maintenance_.add_css_class("canopy-detail-section");
        maintenance_.set_child(service_);
        append(maintenance_);
        button(service_, "设临时原点 (0x05 · 断电消除)", [this] {
            confirm(service_prompt_, "确认将当前位置设为临时原点？（断电后恢复）", CubeMarsSetOrigin{false});
        });
        button(service_, "设永久零点 (0x05 · 写入 Flash)", [this] {
            confirm(service_prompt_, "确认将当前位置设为永久零点？该操作会自动写入 Flash，请先固定负载。",
                    CubeMarsSetOrigin{true});
        });
        prompt(service_, service_prompt_);
        maintenance_.property_expanded().signal_changed().connect([this] { cancel(); });
    }

public:
    CubeMarsDetailPanel(CanopySession& s, const DeviceInstanceSnapshot& dev)
        : DeviceDetailPanelBase(vertical, 10), session_(s), id_(dev.instance_id),
          binding_(std::static_pointer_cast<const CubeMarsState>(dev.state)->binding), limits_(binding_) {
        set_margin(12);
        set_valign(Gtk::Align::START);
        add_css_class("canopy-rs-panel");
        diagnostics();
        local_config();
        v4_section();
        v3_section();
        maintenance();
        update(s.snapshot(), dev);
    }

    bool supports_offline_edits() const override { return true; }

    void update(const SessionSnapshot& snap, const DeviceInstanceSnapshot& dev) override {
        auto& m = *std::static_pointer_cast<const CubeMarsState>(dev.state);
        binding_ = m.binding;
        const bool ready = can_send(snap) && !m.pending;
        idle_ = ready && !m.enabled;
        if (!idle_)
            cancel();

        auto preset = cm::preset(m.binding.model);
        auto l = m.binding.limits();
        text(spec_, std::format("{} · {}:1 · {}pp · Kt {:.4f}", preset.name, l.gear_ratio, l.pole_pairs, l.kt));
        text(proto_label_,
             std::format("{}{}", cm::protocol_name(m.binding.config.protocol), m.bus_fd ? " (总线 FD)" : ""));
        const char* fmt_name = m.feedback_format == cm::FeedbackFormat::FdPreset2_12B ? "CAN FD 预设2 (12B)"
                               : m.feedback_format == cm::FeedbackFormat::FdPreset1_12B ? "CAN FD 预设1 (12B)"
                               : m.feedback_format == cm::FeedbackFormat::V2Mit         ? "V2 标准帧 MIT"
                               : m.has_2a_pos                                           ? "0x29 (8B) + 0x2A (4B)"
                                                                                        : "0x29 经典 (8B)";
        text(fb_format_, m.anchored || m.measured ? fmt_name : "未收到反馈");
        std::string extra =
            m.has_input_current ? std::format(" · 输入电流 {:+.2f} A", m.input_current_a) : std::string{};
        if (m.has_motor_temp)
            extra += std::format(" · 电机温度 {:.0f} °C", m.motor_temp_c);
        text(power_,
             m.measured ? std::format("Iq {:+.2f} A · 转矩 {:+.2f} N·m · 驱动 {:.0f} °C{}", m.current_a,
                                      m.torque_nm, m.driver_temp_c, extra)
                        : "Iq — · 转矩 — · 驱动温度 —");
        text(faults_, m.faulted ? std::format("故障 ({})：{}", m.error_code, m.fault_text)
                                : (m.disable_acked ? "正常（已收到 0x77 失能确认）" : "正常"));
        style(faults_, "canopy-error-text", m.faulted);

        quick_.set_sensitive(idle_ && m.binding.config.protocol != Proto::V2);
        local_.set_sensitive(!m.enabled && (ready || !snap.connected));

        const bool is_v4 = m.binding.config.protocol == Proto::V4;
        const bool is_v3 = m.binding.config.protocol == Proto::V3;
        v4_box_.set_visible(is_v4);
        v3_box_.set_visible(is_v3);

        if (is_v4) {
            bool err = rejected_ || (!m.pending && m.last_status != CubeMarsStatus::Ok);
            style(status_, "canopy-banner-err", err);
            style(status_, "canopy-banner-info", !err);
            text(status_, rejected_   ? "命令未执行，请检查参数范围与状态"
                          : m.pending ? std::format("处理中 · 剩余 {} 项", m.pending)
                          : m.last_status == CubeMarsStatus::Timeout ? "参数读取超时（确认固件为 V4）"
                          : m.last_status == CubeMarsStatus::Failed  ? "命令失败"
                                                                     : "就绪");
            v4_params_.set_sensitive(idle_);
            v4_save_->set_sensitive(idle_);
            for (auto& meta : cm::v4_parameters())
                if (v4_rows_[meta.addr])
                    v4_rows_[meta.addr]->update(m.v4_params[meta.addr]);
        }
        if (is_v3) {
            v3_box_.set_sensitive(idle_);
            v3_apply_->set_sensitive(idle_);
        }
        service_.set_sensitive(idle_);
    }
};
} // namespace

DeviceDetailPanelBase* make_cubemars_detail_panel(CanopySession& s, const DeviceInstanceSnapshot& dev) {
    return Gtk::make_managed<CubeMarsDetailPanel>(s, dev);
}
} // namespace canopy::ui
