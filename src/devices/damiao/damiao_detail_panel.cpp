#include "damiao_ui.h"
#include <gtkmm/dropdown.h>
#include <gtkmm/expander.h>
#include <gtkmm/progressbar.h>
#include <gtkmm/scrolledwindow.h>

namespace canopy::ui {
namespace {
class DamiaoDetailPanel final : public DeviceDetailPanelBase {
    struct Row {
        Gtk::Box* box{};
        Gtk::Entry* entry{};
        Gtk::DropDown* select{};
        Gtk::SpinButton* timeout{};
        Gtk::Label* value{};
        Gtk::Button* revert{};
        bool invalid{};
        std::optional<uint32_t> shown;
    };
    CanopySession& session_;
    uint64_t id_;
    std::shared_ptr<const DamiaoState> motor_;
    std::array<Row, 0x52> rows_{};
    std::array<std::optional<uint32_t>, 0x52> edited_raw_{};
    Gtk::Button read_{"全部读取"}, write_{"写入修改"}, save_{"保存到 Flash"}, clear_{"清除错误"},
        zero_{"设为零点"}, diag_{"刷新诊断"}, undo_{"放弃修改"}, dismiss_{"×"}, confirm_{"确认写入"},
        cancel_{"取消"};
    Gtk::Label status_, warning_, question_, ticks_, bus_;
    Gtk::ProgressBar progress_;
    Gtk::ScrolledWindow scroll_;
    Gtk::Box confirmation_{Gtk::Orientation::VERTICAL, 5};
    bool refreshing_{}, ready_{}, requested_{}, dismissed_{};
    uint64_t saved_{}, epoch_{};
    std::string local_error_;
    void command(DamiaoCommand c) {
        dismissed_ = false;
        saved_ = motor_->param_op.flash_saved_seq;
        local_error_.clear();
        if (!session_.send_device_command(id_, std::move(c)))
            local_error_ = "操作未完成，请检查电机状态和 ID 冲突";
    }
    void changed(uint8_t rid, std::optional<uint32_t> raw) {
        if (refreshing_)
            return;
        auto& r = rows_[rid];
        auto& prev = motor_->params[rid];
        r.invalid = !raw || !damiao_param(rid)->accepts(*raw);
        edited_raw_[rid] = r.invalid || (prev.valid && prev.raw == *raw) ? std::nullopt : raw;
        r.shown = raw;
        saved_ = motor_->param_op.flash_saved_seq;
        local_error_.clear();
        confirmation_.hide();
        refresh();
    }
    void revert(uint8_t rid) {
        edited_raw_[rid].reset();
        auto& r = rows_[rid];
        r.invalid = false;
        r.shown.reset();
        local_error_.clear();
        confirmation_.hide();
    }
    void write(bool confirmed) {
        auto& m = *motor_;
        uint32_t esc = edited_raw_[8].value_or(m.tx_id), mst = edited_raw_[7].value_or(m.rx_id);
        local_error_ = damiao_binding_error(session_.snapshot().devices, {esc, mst}, id_);
        if (!local_error_.empty()) {
            confirmation_.hide();
            refresh();
            return;
        }
        std::string message;
        if (edited_raw_[7] || edited_raw_[8])
            message = std::format("电机 ID：0x{:02X}/0x{:02X} → "
                                  "0x{:02X}/0x{:02X}。应答后自动切换监听。断电保持需保存到 Flash。",
                                  m.tx_id, m.rx_id, esc, mst);
        if (edited_raw_[35])
            message += std::format(
                "波特率将改为 {}。保存并重启后，请匹配适配器的波特率及 FD 模式，否则将无法收到反馈。",
                kDamiaoBaudrates[*edited_raw_[35]]);
        if (!message.empty() && !confirmed) {
            text(question_, message);
            confirmation_.show();
            refresh();
            return;
        }
        DamiaoWriteParams batch;
        for (auto& p : kDamiaoParamTable)
            if (auto raw = edited_raw_[p.rid])
                batch.entries.push_back({p.rid, *raw});
        confirmation_.hide();
        command(std::move(batch));
    }
    void add_row(Gtk::Box& list, const DamiaoParamMeta& p) {
        auto rid = p.rid;
        auto& r = rows_[rid];
        r.box = &box(4);
        r.box->add_css_class("canopy-dm-row");
        auto& caption = box(0, Gtk::Orientation::VERTICAL);
        auto& name = label(std::format("{}  {}", p.key, p.unit), "canopy-mono");
        expand(name);
        caption.append(name);
        auto& description = label(std::string(p.label), "canopy-muted");
        description.add_css_class("canopy-small");
        expand(description);
        caption.append(description);
        caption.set_tooltip_text(std::format("0x{:02X} · {}", rid, p.label));
        r.box->append(caption);
        auto attach = [&](Gtk::Widget& w) {
            w.set_name(std::string(p.key));
            w.set_valign(Gtk::Align::CENTER);
            r.box->append(w);
        };
        if (!p.writable) {
            r.value = &label("—", "canopy-mono");
            attach(*r.value);
        } else if (rid == 10 || rid == 35) {
            std::vector<Glib::ustring> items;
            if (rid == 10)
                items = {"1 · MIT", "2 · 位置速度", "3 · 速度", "4 · 力位混控"};
            else
                for (auto b : kDamiaoBaudrates)
                    items.emplace_back(std::string(b));
            r.select = Gtk::make_managed<Gtk::DropDown>(items);
            r.select->set_selected(GTK_INVALID_LIST_POSITION);
            r.select->property_selected().signal_changed().connect([this, rid] {
                auto val = rows_[rid].select->get_selected();
                if (val != GTK_INVALID_LIST_POSITION)
                    changed(rid, val + (rid == 10));
            });
            attach(*r.select);
        } else if (rid == 9) {
            r.timeout = Gtk::make_managed<Gtk::SpinButton>();
            numeric(*r.timeout, 0, 60000, .05, 2, 0);
            r.timeout->set_width_chars(8);
            r.timeout->set_snap_to_ticks(true);
            r.timeout->set_tooltip_text("0 = 关闭通讯超时");
            r.timeout->signal_value_changed().connect(
                [this] { changed(9, std::lround(rows_[9].timeout->get_value() * 20)); });
            attach(*r.timeout);
        } else {
            r.entry = Gtk::make_managed<Gtk::Entry>();
            r.entry->set_width_chars(11);
            r.entry->set_max_width_chars(12);
            r.entry->set_alignment(1.f);
            r.entry->add_css_class("canopy-mono");
            r.entry->set_placeholder_text("—");
            r.entry->signal_changed().connect([this, rid] {
                if (refreshing_)
                    return;
                auto s = rows_[rid].entry->get_text().raw();
                if (rid == 7 || rid == 8) {
                    changed(rid, motor_id(s));
                    return;
                }
                float v{};
                auto [end, err] = std::from_chars(s.data(), s.data() + s.size(), v);
                if (err != std::errc{} || end != s.data() + s.size())
                    changed(rid, {});
                else
                    changed(rid, std::bit_cast<uint32_t>(v));
            });
            attach(*r.entry);
        }
        if (p.writable) {
            r.revert = Gtk::make_managed<Gtk::Button>("↺");
            r.revert->set_valign(Gtk::Align::CENTER);
            r.revert->set_tooltip_text("还原此项");
            r.revert->signal_clicked().connect([this, rid] {
                revert(rid);
                refresh();
            });
            r.box->append(*r.revert);
        }
        list.append(*r.box);
        if (rid == 9) {
            ticks_.add_css_class("canopy-muted");
            list.append(ticks_);
        }
        if (rid == 35) {
            bus_.set_halign(Gtk::Align::END);
            list.append(bus_);
        }
    }
    void display(const DamiaoParamMeta& p, Row& r, uint32_t raw) {
        if (r.shown == raw || (r.shown && editing(*r.box)))
            return;
        r.shown = raw;
        if (r.value)
            text(*r.value, p.type == DamiaoParamType::Float ? std::format("{:.7g}", std::bit_cast<float>(raw))
                                                            : std::to_string(raw));
        if (r.entry)
            r.entry->set_text(p.type == DamiaoParamType::Float ? std::format("{}", std::bit_cast<float>(raw))
                                                               : std::format("0x{:02X}", raw));
        if (r.select)
            r.select->set_selected(raw - (p.rid == 10));
        if (r.timeout)
            r.timeout->set_value(raw * .05);
    }
    void refresh() {
        refreshing_ = true;
        auto& m = *motor_;
        auto& op = m.param_op;
        bool idle = ready_ && !op.active;
        bool editable = idle && !m.enabled;
        if (!editable)
            confirmation_.hide();
        bool asking = confirmation_.get_visible();
        unsigned count = 0;
        std::string invalid;
        for (auto& p : kDamiaoParamTable) {
            auto& r = rows_[p.rid];
            auto& v = m.params[p.rid];
            auto& edit = edited_raw_[p.rid];
            if (v.valid && edit == v.raw)
                edit.reset();
            bool dirty = edit.has_value() || r.invalid;
            if (r.invalid && invalid.empty())
                invalid = std::format("{} 数值无效或越界", p.key);
            if (!dirty && v.valid)
                display(p, r, v.raw);
            if (!p.writable)
                continue;
            count += dirty;
            r.box->set_sensitive(editable && !asking && v.valid);
            style(*r.box, "canopy-param-dirty", dirty);
            r.revert->set_visible(dirty);
        }
        if (m.has_param(9))
            text(ticks_, std::format("= {} × 50 µs", edited_raw_[9].value_or(m.params[9].raw)));
        bus_.set_visible(m.has_param(35));
        ticks_.set_visible(m.has_param(9));
        if (m.has_param(35)) {
            bool fd = edited_raw_[35].value_or(m.params[35].raw) >= 5;
            text(bus_, fd ? "CAN FD" : "CAN 2.0B");
            pill(bus_, fd ? "wisp" : "idle");
        }
        if (m.has_param(59) && m.has_param(3))
            rows_[3].entry->set_tooltip_text(
                std::format("≈ {:.2f} A", std::bit_cast<float>(edited_raw_[3].value_or(m.params[3].raw)) *
                                              m.param_float(59)));
        write_.set_sensitive(editable && count && invalid.empty() && !asking);
        auto caption = count ? std::format("写入修改 ({})", count) : "写入修改";
        if (write_.get_label().raw() != caption)
            write_.set_label(caption);
        style(write_, "canopy-primary", count != 0);
        read_.set_sensitive(idle && !asking);
        diag_.set_sensitive(idle && !asking);
        save_.set_sensitive(editable && !count);
        clear_.set_sensitive(ready_);
        zero_.set_sensitive(idle && !m.enabled && !m.mode_uncertain);
        undo_.set_sensitive(count && !asking);
        progress_.set_visible(op.active);
        auto line = firmware(m);
        if (op.active) {
            progress_.set_fraction(double(op.completed) / op.total);
            line +=
                std::format(" · 参数 {}/{} ({})", op.completed, op.total, damiao_param(op.current_rid)->key);
        } else if (op.flash_saved_seq > saved_)
            line += " · 已写入 Flash";
        text(status_, line);
        auto error = local_error_.empty() ? invalid : local_error_;
        if (error.empty() && !dismissed_)
            error = op.last_error;
        dismiss_.set_visible(!op.last_error.empty() && !dismissed_);
        if (error.empty() && m.enabled)
            error = "电机已使能：参数只读，请先失能再写入或保存到 Flash";
        warning_.set_visible(!error.empty());
        text(warning_, error);
        refreshing_ = false;
    }

public:
    DamiaoDetailPanel(CanopySession& session, const DeviceInstanceSnapshot& dev)
        : DeviceDetailPanelBase(Gtk::Orientation::VERTICAL, 6), session_(session), id_(dev.instance_id) {
        add_css_class("canopy-dm-panel");
        set_margin(10);
        set_vexpand(true);
        auto tools = [this](std::initializer_list<Gtk::Button*> actions) {
            auto& row = box(4);
            for (auto* b : actions) {
                b->set_hexpand(true);
                row.append(*b);
            }
            append(row);
        };
        tools({&read_, &write_, &save_});
        tools({&clear_, &zero_, &diag_, &undo_});
        read_.signal_clicked().connect([this] { command(DamiaoReadAllParams{}); });
        diag_.signal_clicked().connect([this] { command(DamiaoReadDiagnostics{}); });
        save_.signal_clicked().connect([this] { command(DamiaoSaveFlash{}); });
        write_.signal_clicked().connect([this] { write(false); });
        clear_.signal_clicked().connect([this] { command(DamiaoClearError{}); });
        zero_.signal_clicked().connect([this] { command(DamiaoSetZero{}); });
        undo_.signal_clicked().connect([this] {
            for (auto& p : kDamiaoParamTable)
                if (p.writable)
                    revert(p.rid);
            refresh();
        });
        status_.add_css_class("canopy-muted");
        append(status_);
        append(progress_);
        auto& banner = box(4);
        warning_.set_wrap(true);
        warning_.set_hexpand(true);
        warning_.add_css_class("canopy-banner-warn");
        dismiss_.signal_clicked().connect([this] {
            dismissed_ = true;
            refresh();
        });
        banner.append(warning_);
        banner.append(dismiss_);
        append(banner);
        question_.set_wrap(true);
        question_.add_css_class("canopy-banner-warn");
        auto& choices = box();
        choices.append(cancel_);
        choices.append(confirm_);
        cancel_.signal_clicked().connect([this] {
            confirmation_.hide();
            refresh();
        });
        confirm_.signal_clicked().connect([this] { write(true); });
        confirmation_.append(question_);
        confirmation_.append(choices);
        confirmation_.hide();
        append(confirmation_);
        auto& content = box(8, Gtk::Orientation::VERTICAL);
        const char* sections[] = {"通信与总线", "控制与映射限幅", "保护与电机参数", "内部环路 PID",
                                  "只读硬件信息"};
        for (unsigned i = 0; i < 5; ++i) {
            auto& section = *Gtk::make_managed<Gtk::Expander>(sections[i]);
            section.add_css_class("canopy-surface");
            section.set_expanded(i < 2);
            auto& list = box(3, Gtk::Orientation::VERTICAL);
            list.set_margin_top(6);
            if (i == 1)
                list.append(label("写入后自动同步编解码范围与滑条限位", "canopy-muted"));
            for (auto& p : kDamiaoParamTable)
                if (unsigned(p.group) == i)
                    add_row(list, p);
            section.set_child(list);
            content.append(section);
        }
        scroll_.set_vexpand(true);
        scroll_.set_policy(Gtk::PolicyType::NEVER, Gtk::PolicyType::AUTOMATIC);
        scroll_.set_child(content);
        append(scroll_);
        saved_ = std::static_pointer_cast<const DamiaoState>(dev.state)->param_op.flash_saved_seq;
        update(session.snapshot(), dev);
    }
    void update(const SessionSnapshot& s, const DeviceInstanceSnapshot& dev) override {
        motor_ = std::static_pointer_cast<const DamiaoState>(dev.state);
        ready_ = can_send(s);
        if (!ready_ || motor_->connection_epoch != epoch_)
            requested_ = false;
        epoch_ = motor_->connection_epoch;
        if (ready_ && !requested_ && !motor_->param_op.active) {
            requested_ = true;
            if (!motor_->all_params_loaded)
                command(DamiaoReadAllParams{});
        }
        refresh();
    }
};
} // namespace
DeviceDetailPanelBase* make_damiao_detail(CanopySession& session, const DeviceInstanceSnapshot& dev) {
    return Gtk::make_managed<DamiaoDetailPanel>(session, dev);
}
} // namespace canopy::ui
