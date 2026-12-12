#include "tx_pane.h"
#include "widgets.h"
#include <gtkmm/checkbutton.h>
#include <gtkmm/scrolledwindow.h>
#include <gtkmm/stackswitcher.h>
#include <cmath>
namespace canopy::ui {
class FrameEditor final : public Gtk::Box {
    Gtk::Entry id_, bytes_;
    Gtk::CheckButton ext_{"EXT"}, fd_{"FD"}, brs_{"BRS"};
    Gtk::Label count_;
    Gtk::Button action_;
    bool ready_{}, fd_available_{};
    std::optional<CanFrame> validate() {
        CanFrame f{.extended = ext_.get_active(), .fd = fd_.get_active(), .brs = brs_.get_active()};
        auto id = parse_id(id_.get_text().raw());
        bool id_ok = id && *id <= (f.extended ? 0x1fffffffu : 0x7ffu);
        if (id_ok)
            f.id = *id;
        style(id_, "canopy-invalid", !id_ok);
        bool valid = true;
        auto data = bytes_.get_text().raw();
        std::string_view rest(data);
        while (!rest.empty()) {
            if (rest.front() == ' ' || rest.front() == '\t') {
                rest.remove_prefix(1);
                continue;
            }
            if (rest.size() < 2 || f.dlc == 64) {
                valid = false;
                break;
            }
            auto b = parse_id(rest.substr(0, 2));
            if (!b) {
                valid = false;
                break;
            }
            f.data[f.dlc++] = *b;
            rest.remove_prefix(2);
        }
        valid = valid && valid_tx(f);
        style(bytes_, "canopy-invalid", !valid);
        text(count_, valid ? std::format("{} B", f.dlc) : "无效");
        bool ok = ready_ && valid && id_ok && (!f.fd || fd_available_);
        action_.set_sensitive(ok);
        action_.set_tooltip_text(f.fd && !fd_available_ ? "请先连接 CAN FD 总线" : "");
        if (ok)
            return f;
        return {};
    }

public:
    FrameEditor(const char* action, std::function<void(CanFrame)> submit)
        : Gtk::Box(Gtk::Orientation::HORIZONTAL, 7), action_(action) {
        set_hexpand(true);
        append(label("CAN ID", "canopy-muted"));
        id_.set_width_chars(10);
        id_.set_max_width_chars(10);
        id_.add_css_class("canopy-mono");
        id_.set_text("0x001");
        append(id_);
        append(ext_);
        append(fd_);
        append(brs_);
        bytes_.set_placeholder_text("数据 (Hex)");
        bytes_.add_css_class("canopy-mono");
        bytes_.set_width_chars(12);
        bytes_.set_hexpand(true);
        append(bytes_);
        count_.add_css_class("canopy-muted");
        count_.set_size_request(36, -1);
        append(count_);
        action_.add_css_class("canopy-primary");
        append(action_);
        brs_.set_sensitive(false);
        fd_.signal_toggled().connect([this] {
            if (!fd_.get_active())
                brs_.set_active(false);
            brs_.set_sensitive(fd_.get_active());
            validate();
        });
        for (auto* w : {&ext_, &brs_})
            w->signal_toggled().connect([this] { validate(); });
        for (auto* w : {&bytes_, &id_})
            w->signal_changed().connect([this] { validate(); });
        action_.signal_clicked().connect([this, submit] {
            if (auto f = validate())
                submit(*f);
        });
        validate();
    }
    void load(const CanFrame& f, bool keep_id = false) {
        if (!keep_id) {
            id_.set_text(can_id(f));
            ext_.set_active(f.extended);
        }
        fd_.set_active(f.fd);
        brs_.set_active(f.brs);
        bytes_.set_text(payload(f));
    }
    void update(const SessionSnapshot& s) {
        if (ready_ != can_send(s) || fd_available_ != s.config.fd) {
            ready_ = can_send(s);
            fd_available_ = s.config.fd;
            validate();
        }
    }
};

class SlotRow final : public Gtk::Box {
    Gtk::Label number_, status_, id_, period_, data_, stats_;
    Gtk::Button start_{"启动"}, stop_{"停止"}, clear_{"清空"};

public:
    SlotRow(CanopySession& session, int index) : Gtk::Box(Gtk::Orientation::HORIZONTAL, 10) {
        set_name(std::format("slot-{}", index));
        add_css_class("canopy-slot");
        number_.set_text(std::format("Slot {}", index));
        number_.set_size_request(58, -1);
        status_.set_size_request(62, -1);
        id_.set_size_request(132, -1);
        period_.set_size_request(100, -1);
        expand(data_);
        stats_.set_size_request(136, -1);
        for (auto* l : {&number_, &status_, &id_, &period_, &data_, &stats_}) {
            if (l != &status_)
                l->add_css_class("canopy-mono");
            append(*l);
        }
        auto action = [&](Gtk::Button& b, sched_action_t op) {
            b.signal_clicked().connect([&session, op, index] { session.control_slots(op, 1 << index); });
            append(b);
        };
        action(start_, WISP_SCHED_START);
        action(stop_, WISP_SCHED_STOP);
        action(clear_, WISP_SCHED_CLEAR);
    }
    void update(const SessionSnapshot& s, const SlotState& slot) {
        auto& c = slot.cfg;
        bool set = c.period_us > 0;
        text(status_, slot.active ? "运行中" : set ? "已配置" : "空");
        pill(status_, slot.active ? "ok" : set ? "wisp" : "idle");
        text(id_, set ? can_id(c.frame) + (c.frame.extended ? " EXT" : "") : "—");
        text(period_, set ? std::format("{:g} ms", c.period_us / 1000.) : "—");
        text(data_, set ? (c.frame.brs ? "FD BRS  " : c.frame.fd ? "FD  " : "") + payload(c.frame) : "—");
        text(stats_, std::format("{} / {}", slot.tx_ok, slot.tx_err));
        start_.set_sensitive(set && can_send(s) && !slot.active && (!c.frame.fd || s.config.fd));
        stop_.set_sensitive(slot.active);
        clear_.set_sensitive(set && s.connected && !upgrading(s));
    }
};
TxPane::TxPane(CanopySession& session, Gtk::Paned& split)
    : Gtk::Box(Gtk::Orientation::VERTICAL), session_(session), split_(split),
      slot_({"0", "1", "2", "3", "4", "5", "6", "7"}) {
    add_css_class("canopy-surface");
    auto& toolbar = box(14);
    toolbar.add_css_class("canopy-toolbar");
    open_.set_active(true);
    open_.add_css_class("canopy-disclosure");
    auto& disclosure = box(4);
    disclosure.append(icon("disclosure", 16));
    disclosure.append(label("发送与周期调度"));
    open_.set_child(disclosure);
    open_.set_name("tx-disclosure");
    toolbar.append(open_);
    auto& modes = *Gtk::make_managed<Gtk::StackSwitcher>();
    modes.add_css_class("canopy-modes");
    modes.set_stack(tabs_);
    toolbar.append(modes);
    hint_.add_css_class("canopy-muted");
    expand(hint_);
    toolbar.append(hint_);
    append(toolbar);
    auto& single = box(14, Gtk::Orientation::VERTICAL);
    single.set_margin(16);
    single_ = Gtk::make_managed<FrameEditor>("发送", [this](CanFrame f) { session_.send_frame(f); });
    single_->set_name("single-editor");
    single.append(*single_);
    auto& presets = box();
    presets.append(label("快速预设", "canopy-muted"));
    auto preset = [&](const char* title, CanFrame f) {
        auto& b = *Gtk::make_managed<Gtk::Button>(title);
        b.signal_clicked().connect([this, f] { single_->load(f, true); });
        presets.append(b);
    };
    DamiaoMitCodec codec;
    preset("达妙使能", codec.special(1, MotorAction::Enable));
    preset("达妙失能", codec.special(1, MotorAction::Disable));
    preset("达妙设零", codec.special(1, MotorAction::SetZero));
    CanFrame test{.fd = true, .brs = true, .dlc = 16};
    for (int i = 0; i < 16; ++i)
        test.data[i] = i;
    preset("测试 FD 16B", test);
    single.append(presets);
    auto& periodic = box(6, Gtk::Orientation::VERTICAL);
    periodic.set_margin(10);
    auto& strip = box(12);
    strip.append(mode_);
    strip.append(label("SET 后需手动 START；断连/停总线自动停发", "canopy-muted"));
    auto& legend = label("计数 · tx_ok / tx_err", "canopy-muted");
    legend.set_hexpand(true);
    legend.set_xalign(1);
    strip.append(legend);
    strip.append(stop_);
    periodic.append(strip);
    stop_.signal_clicked().connect([this] { session_.control_slots(WISP_SCHED_STOP, 255); });
    auto& editor = box(7);
    editor_.append(editor);
    editor.append(label("Slot"));
    editor.append(slot_);
    editor.append(label("周期 (ms)"));
    numeric(period_, .5, 10000, .5, 3, 10);
    period_.set_width_chars(10);
    editor.append(period_);
    periodic_ = Gtk::make_managed<FrameEditor>("配置 (SET)", [this](CanFrame f) {
        period_.update();
        session_.configure_slot(slot_.get_selected(),
                                {f, uint32_t(std::lround(period_.get_value() * 1000))});
    });
    periodic_->set_name("slot-editor");
    editor_.append(*periodic_);
    periodic.append(editor_);
    slot_.property_selected().signal_changed().connect([this] {
        auto c = session_.snapshot().slots.at(slot_.get_selected()).cfg;
        if (c.period_us) {
            periodic_->load(c.frame);
            period_.set_value(c.period_us / 1000.);
        }
    });
    auto& list = box(2, Gtk::Orientation::VERTICAL);
    for (unsigned i = 0; i < rows_.size(); ++i) {
        rows_[i] = Gtk::make_managed<SlotRow>(session_, i);
        list.append(*rows_[i]);
    }
    auto& scroll = *Gtk::make_managed<Gtk::ScrolledWindow>();
    scroll.set_child(list);
    scroll.set_vexpand(true);
    scroll.set_min_content_height(48);
    periodic.append(scroll);
    tabs_.set_vhomogeneous(false);
    tabs_.add(single, "single", "单次发送");
    tabs_.add(periodic, "periodic", "周期调度 (8 槽)");
    tabs_.set_vexpand(true);
    append(tabs_);
    open_.signal_toggled().connect([this] { layout(); });
    tabs_.property_visible_child().signal_changed().connect([this] {
        open_.set_active(true);
        layout();
    });
    for (auto* w = modes.get_first_child(); w; w = w->get_next_sibling())
        if (auto* b = dynamic_cast<Gtk::Button*>(w))
            b->signal_clicked().connect([this] { open_.set_active(true); });
}
void TxPane::set_compact(bool compact) {
    editor_.set_orientation(compact ? Gtk::Orientation::VERTICAL : Gtk::Orientation::HORIZONTAL);
}
void TxPane::layout() {
    tabs_.set_visible(open_.get_active());
    split_.set_position(!open_.get_active()                          ? 10000
                        : tabs_.get_visible_child_name() == "single" ? 460
                                                                     : 253);
}
void TxPane::compose(const CanFrame& frame, bool periodic) {
    open_.set_active(true);
    tabs_.set_visible_child(periodic ? "periodic" : "single");
    if (!periodic) {
        single_->load(frame);
        return;
    }
    auto s = session_.snapshot();
    for (unsigned i = 0; i < s.slots.size(); ++i)
        if (!s.slots[i].cfg.period_us) {
            slot_.set_selected(i);
            periodic_->load(frame);
            return;
        }
    hint_.set_text("没有空槽，请先清空一个任务");
}
void TxPane::update(const SessionSnapshot& s) {
    text(mode_, s.mcu_scheduler ? "MCU 硬件 8 槽 (WispCAN)" : "主机软件定时 (通用降级)");
    pill(mode_, s.mcu_scheduler ? "wisp" : "warn");
    stop_.set_sensitive(active_slots(s));
    single_->update(s);
    periodic_->update(s);
    for (unsigned i = 0; i < rows_.size(); ++i)
        rows_[i]->update(s, s.slots[i]);
    if (std::ranges::any_of(s.slots, [](auto& slot) { return !slot.cfg.period_us; }))
        text(hint_, "");
}
} // namespace canopy::ui
