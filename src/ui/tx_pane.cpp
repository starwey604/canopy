#include "tx_pane.h"
#include "widgets.h"
#include <glibmm/main.h>
#include <gtkmm/checkbutton.h>
#include <gtkmm/dropdown.h>
#include <gtkmm/scrolledwindow.h>
#include <gtkmm/stackpage.h>
#include <gtkmm/stackswitcher.h>
#include <cmath>

namespace canopy::ui {
namespace {
constexpr int slot_count = 8;
constexpr int w_number = 34, w_status = 64, w_id = 118, w_period = 84, w_ok = 84, w_err = 52, w_actions = 108;
} // namespace

class FrameEditor final : public Gtk::Box {
    Gtk::Entry id_, bytes_;
    Gtk::DropDown kind_{std::vector<Glib::ustring>{"CAN 2.0", "CAN FD", "CAN FD + BRS"}};
    Gtk::CheckButton ext_{"扩展帧"};
    Gtk::Label count_;
    Gtk::Button action_;
    std::function<void(CanFrame)> submit_;
    bool ready_{}, fd_available_{};

    // Parse the fields without regard to the connection state.
    std::optional<CanFrame> parse(bool mark) {
        auto k = kind_.get_selected();
        CanFrame f{.extended = ext_.get_active(), .fd = k >= 1, .brs = k == 2};
        auto id = parse_id(id_.get_text().raw());
        bool id_ok = id && *id <= (f.extended ? 0x1fffffffu : 0x7ffu);
        if (id_ok)
            f.id = *id;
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
            f.data[f.dlc++] = uint8_t(*b);
            rest.remove_prefix(2);
        }
        valid = valid && valid_tx(f);
        if (mark) {
            style(id_, "canopy-invalid", !id_ok);
            style(bytes_, "canopy-invalid", !valid);
            auto padded = can_dlc_to_len(can_len_to_dlc(f.dlc));
            text(count_, !valid                    ? (f.dlc > 8 && !f.fd ? "超过 8 B" : "无效")
                         : f.fd && padded != f.dlc ? std::format("{}→{} B", f.dlc, padded)
                                                   : std::format("{} B", f.dlc));
            count_.set_tooltip_text(valid && f.fd && padded != f.dlc
                                        ? std::format("CAN FD 帧长度会补齐到 {} 字节", padded)
                                        : "");
        }
        if (valid && id_ok)
            return f;
        return {};
    }
    std::optional<CanFrame> validate() {
        auto f = parse(true);
        bool ok = ready_ && f && (!f->fd || fd_available_);
        action_.set_sensitive(ok);
        action_.set_tooltip_text(!ready_                            ? "连接适配器并启动总线后可发送"
                                 : f && f->fd && !fd_available_ ? "当前总线未启用 CAN FD"
                                                                 : "");
        if (ok)
            return f;
        return {};
    }
    void fire() {
        if (auto f = validate())
            submit_(*f);
    }

public:
    FrameEditor(const char* action, std::function<void(CanFrame)> submit)
        : Gtk::Box(Gtk::Orientation::HORIZONTAL, 8), action_(action), submit_(std::move(submit)) {
        set_hexpand(true);
        append(label("CAN ID", "canopy-muted"));
        id_.set_width_chars(10);
        id_.set_max_width_chars(10);
        id_.add_css_class("canopy-mono");
        id_.set_text("0x001");
        id_.set_name("frame-id");
        append(id_);
        kind_.set_name("frame-type");
        kind_.set_tooltip_text("帧类型");
        append(kind_);
        ext_.set_name("frame-ext");
        ext_.set_tooltip_text("29 位扩展标识符");
        append(ext_);
        bytes_.set_placeholder_text("数据，如 01 02 0A FF");
        bytes_.add_css_class("canopy-mono");
        bytes_.set_width_chars(12);
        bytes_.set_hexpand(true);
        bytes_.set_name("frame-data");
        append(bytes_);
        count_.add_css_class("canopy-muted");
        count_.set_size_request(44, -1);
        count_.set_xalign(1);
        append(count_);
        action_.add_css_class("canopy-primary");
        action_.set_name("frame-submit");
        append(action_);
        kind_.property_selected().signal_changed().connect([this] { validate(); });
        ext_.signal_toggled().connect([this] { validate(); });
        for (auto* w : {&bytes_, &id_}) {
            w->signal_changed().connect([this] { validate(); });
            w->signal_activate().connect([this] { fire(); });
        }
        action_.signal_clicked().connect([this] { fire(); });
        validate();
    }
    void load(const CanFrame& f, bool keep_id = false) {
        if (!keep_id) {
            id_.set_text(can_id(f));
            ext_.set_active(f.extended);
        }
        kind_.set_selected(f.fd ? (f.brs ? 2 : 1) : 0);
        bytes_.set_text(payload(f));
    }
    std::optional<CanFrame> current() { return parse(false); }
    void focus_data() { bytes_.grab_focus(); }
    void update(const SessionSnapshot& s) {
        if (ready_ != can_send(s) || fd_available_ != s.config.fd) {
            ready_ = can_send(s);
            fd_available_ = s.config.fd;
            validate();
        }
    }
};

class SlotRow final : public Gtk::Box {
    int index_;
    Gtk::Label number_, status_, id_, period_, data_, ok_, err_;
    Gtk::Button toggle_, edit_, clear_;
    bool active_{};

public:
    SlotRow(CanopySession& session, int index, std::function<void(int)> edit)
        : Gtk::Box(Gtk::Orientation::HORIZONTAL, 10), index_(index) {
        set_name(std::format("slot-{}", index));
        add_css_class("canopy-slot");
        number_.set_text(std::to_string(index));
        number_.set_size_request(w_number, -1);
        status_.set_size_request(w_status, -1);
        status_.set_halign(Gtk::Align::START);
        status_.set_name(std::format("slot-{}-status", index));
        auto& status_cell = box(0);
        status_cell.set_size_request(w_status, -1);
        status_cell.append(status_);
        id_.set_size_request(w_id, -1);
        period_.set_size_request(w_period, -1);
        expand(data_);
        ok_.set_size_request(w_ok, -1);
        err_.set_size_request(w_err, -1);
        ok_.set_xalign(1);
        err_.set_xalign(1);
        for (auto* l : {&number_, &id_, &period_, &data_, &ok_, &err_}) {
            l->add_css_class("canopy-mono");
            if (l != &data_)
                l->set_xalign(l == &ok_ || l == &err_ ? 1 : 0);
        }
        append(number_);
        append(status_cell);
        append(id_);
        append(period_);
        append(data_);
        append(ok_);
        append(err_);
        auto& actions = box(4);
        actions.set_size_request(w_actions, -1);
        actions.set_halign(Gtk::Align::END);
        for (auto [b, icon_name, tip, suffix] :
             {std::tuple<Gtk::Button*, const char*, const char*, const char*>{&toggle_, "play", "启动", "toggle"},
              {&edit_, "edit", "编辑", "edit"},
              {&clear_, "trash", "删除", "clear"}}) {
            set_icon(*b, icon_name);
            b->set_tooltip_text(tip);
            b->set_name(std::format("slot-{}-{}", index, suffix));
            b->add_css_class("canopy-icon-button");
            b->add_css_class("canopy-flat");
            actions.append(*b);
        }
        append(actions);
        toggle_.signal_clicked().connect([this, &session] {
            session.control_slots(active_ ? WISP_SCHED_STOP : WISP_SCHED_START, uint8_t(1u << index_));
        });
        edit_.signal_clicked().connect([this, edit] { edit(index_); });
        clear_.signal_clicked().connect(
            [this, &session] { session.control_slots(WISP_SCHED_CLEAR, uint8_t(1u << index_)); });
    }
    void update(const SessionSnapshot& s, const SlotState& slot) {
        auto& c = slot.cfg;
        bool set = c.period_us > 0;
        set_visible(set);
        if (!set)
            return;
        active_ = slot.active;
        text(status_, slot.active ? "运行中" : "已停止");
        pill(status_, slot.active ? "ok" : "idle");
        text(id_, can_id(c.frame) + (c.frame.extended ? " EXT" : ""));
        text(period_, std::format("{:g} ms", c.period_us / 1000.));
        text(data_, (c.frame.brs ? "FD·BRS  " : c.frame.fd ? "FD  " : "") + (c.frame.dlc ? payload(c.frame) : "—"));
        data_.set_tooltip_text(data_.get_text());
        text(ok_, std::to_string(slot.tx_ok));
        text(err_, std::to_string(slot.tx_err));
        style(err_, "canopy-error-text", slot.tx_err > 0);
        style(err_, "canopy-muted", slot.tx_err == 0);
        set_icon(toggle_, slot.active ? "pause" : "play");
        toggle_.set_tooltip_text(slot.active ? "停止" : "启动");
        toggle_.set_sensitive(slot.active || (can_send(s) && (!c.frame.fd || s.config.fd)));
        edit_.set_sensitive(s.connected && !upgrading(s));
        clear_.set_sensitive(s.connected && !upgrading(s));
    }
};

TxPane::TxPane(CanopySession& session, AppSettings& settings, Gtk::Paned& split)
    : Gtk::Box(Gtk::Orientation::VERTICAL), session_(session), settings_(settings), split_(split) {
    add_css_class("canopy-surface");
    auto& toolbar = box(14);
    toolbar.add_css_class("canopy-toolbar");
    open_.set_active(true);
    open_.add_css_class("canopy-disclosure");
    auto& disclosure = box(4);
    disclosure.append(icon("disclosure", 16));
    disclosure.append(label("发送"));
    open_.set_child(disclosure);
    open_.set_name("tx-disclosure");
    open_.set_tooltip_text("展开或收起发送面板");
    toolbar.append(open_);
    auto& modes = *Gtk::make_managed<Gtk::StackSwitcher>();
    modes.add_css_class("canopy-modes");
    modes.set_stack(tabs_);
    toolbar.append(modes);
    auto& spacer = box(0);
    spacer.set_hexpand(true);
    toolbar.append(spacer);
    append(toolbar);

    // Single shot
    auto& single = box(12, Gtk::Orientation::VERTICAL);
    single.set_margin(14);
    single_ = Gtk::make_managed<FrameEditor>("发送", [this](CanFrame f) { send(f); });
    single_->set_name("single-editor");
    single.append(*single_);
    auto& quick = box(8);
    quick.append(label("常用", "canopy-muted"));
    auto& strip = *Gtk::make_managed<Gtk::ScrolledWindow>();
    strip.set_policy(Gtk::PolicyType::AUTOMATIC, Gtk::PolicyType::NEVER);
    strip.set_hexpand(true);
    auto& chips = box(6);
    favorites_.set_name("favorites");
    chips.append(favorites_);
    favorites_empty_.set_text("收藏常用帧后，单击即可填入");
    favorites_empty_.add_css_class("canopy-muted");
    chips.append(favorites_empty_);
    strip.set_child(chips);
    quick.append(strip);

    auto& star = *Gtk::make_managed<Gtk::Popover>();
    auto& star_box = box(6);
    star_box.set_margin(8);
    star_name_ = Gtk::make_managed<Gtk::Entry>();
    star_name_->set_placeholder_text("名称");
    star_name_->set_name("favorite-name");
    star_name_->set_width_chars(16);
    auto& save = *Gtk::make_managed<Gtk::Button>("收藏");
    save.add_css_class("canopy-primary");
    save.set_name("favorite-save");
    star_box.append(*star_name_);
    star_box.append(save);
    star.set_child(star_box);
    star_.set_popover(star);
    star_.set_icon_name("canopy-star-symbolic");
    star_.set_tooltip_text("收藏当前帧");
    star_.set_name("favorite-add");
    star_.add_css_class("canopy-icon-button");
    auto store = [this, &star] {
        auto f = single_->current();
        if (!f)
            return;
        auto name = star_name_->get_text().raw();
        settings_.add_favorite({name.empty() ? can_id(*f) : name, *f});
        rebuild_favorites();
        star.popdown();
    };
    save.signal_clicked().connect(store);
    star_name_->signal_activate().connect(store);
    star.signal_show().connect([this] {
        auto f = single_->current();
        star_name_->set_text(f ? can_id(*f) : "");
        star_name_->grab_focus();
    });
    quick.append(star_);

    auto& recent = *Gtk::make_managed<Gtk::Popover>();
    recent_list_.set_margin(6);
    recent.set_child(recent_list_);
    recent_.set_popover(recent);
    recent_.set_icon_name("canopy-history-symbolic");
    recent_.set_tooltip_text("最近发送");
    recent_.set_name("recent-menu");
    recent_.add_css_class("canopy-icon-button");
    quick.append(recent_);
    single.append(quick);
    rebuild_favorites();
    rebuild_recent();

    // Periodic
    auto& periodic = box(8, Gtk::Orientation::VERTICAL);
    periodic.set_margin(12);
    periodic.set_margin_top(10);
    auto& head = box(10);
    engine_.set_name("slot-engine");
    head.append(engine_);
    usage_.add_css_class("canopy-muted");
    usage_.set_name("slot-usage");
    head.append(usage_);
    hint_.add_css_class("canopy-error-text");
    expand(hint_);
    head.append(hint_);
    stop_.set_name("slot-stop-all");
    stop_.set_tooltip_text("停止所有周期任务");
    head.append(stop_);
    periodic.append(head);
    stop_.signal_clicked().connect([this] { session_.control_slots(WISP_SCHED_STOP, 255); });

    auto& header = box(10);
    header.add_css_class("canopy-table-header");
    auto column = [&](const char* title, int width, bool right = false) {
        auto& l = label(title);
        if (width > 0)
            l.set_size_request(width, -1);
        else
            l.set_hexpand(true);
        l.set_xalign(right ? 1 : 0);
        header.append(l);
    };
    column("#", w_number);
    column("状态", w_status);
    column("CAN ID", w_id);
    column("周期", w_period);
    column("数据", 0);
    column("已发送", w_ok, true);
    column("失败", w_err, true);
    column("", w_actions);
    periodic.append(header);
    auto& list = box(0, Gtk::Orientation::VERTICAL);
    for (int i = 0; i < slot_count; ++i) {
        rows_[i] = Gtk::make_managed<SlotRow>(session_, i, [this](int slot) { edit_slot(slot); });
        list.append(*rows_[i]);
    }
    auto& add = box(6);
    add.append(icon("add", 14));
    add.append(label("添加周期任务"));
    add_slot_.set_child(add);
    add_slot_.set_name("slot-add");
    add_slot_.add_css_class("canopy-add-row");
    add_slot_.set_halign(Gtk::Align::START);
    add_slot_.signal_clicked().connect([this] {
        auto s = session_.snapshot();
        for (int i = 0; i < slot_count; ++i)
            if (!s.slots[i].cfg.period_us) {
                edit_slot(i);
                return;
            }
        text(hint_, "8 个槽位已用满，请先删除一个任务");
    });
    list.append(add_slot_);

    auto& editor = box(8);
    editor.add_css_class("canopy-slot-editor");
    editor_title_.add_css_class("canopy-section");
    editor.append(editor_title_);
    editor.append(label("周期", "canopy-muted"));
    numeric(period_, .5, 10000, .5, 3, 10);
    period_.set_width_chars(8);
    period_.set_name("slot-period");
    editor.append(period_);
    editor.append(label("ms", "canopy-muted"));
    periodic_ = Gtk::make_managed<FrameEditor>("保存", [this](CanFrame f) {
        period_.update();
        if (editing_slot_ >= 0 &&
            session_.configure_slot(uint8_t(editing_slot_), {f, uint32_t(std::lround(period_.get_value() * 1000))}))
            close_editor();
    });
    periodic_->set_name("slot-editor");
    editor.append(*periodic_);
    auto& cancel = *Gtk::make_managed<Gtk::Button>("取消");
    cancel.set_name("slot-cancel");
    cancel.signal_clicked().connect([this] { close_editor(); });
    editor.append(cancel);
    editor_reveal_.set_child(editor);
    editor_reveal_.set_reveal_child(false);
    editor_reveal_.set_transition_type(Gtk::RevealerTransitionType::SLIDE_DOWN);
    list.append(editor_reveal_);

    auto& scroll = *Gtk::make_managed<Gtk::ScrolledWindow>();
    scroll.set_policy(Gtk::PolicyType::NEVER, Gtk::PolicyType::AUTOMATIC);
    scroll.set_child(list);
    scroll.set_vexpand(true);
    scroll.set_min_content_height(48);
    periodic.append(scroll);
    tabs_.set_vhomogeneous(false);
    tabs_.add(single, "single", "单次发送");
    tabs_.add(periodic, "periodic", "周期发送");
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

void TxPane::send(const CanFrame& f) {
    if (session_.send_frame(f)) {
        settings_.push_recent(f);
        rebuild_recent();
    }
}

void TxPane::rebuild_favorites() {
    while (auto* child = favorites_.get_first_child())
        favorites_.remove(*child);
    auto& list = settings_.favorites();
    for (size_t i = 0; i < list.size(); ++i) {
        auto& chip = box(0);
        chip.add_css_class("canopy-chip");
        chip.set_name(std::format("favorite-{}", i));
        auto& fill = *Gtk::make_managed<Gtk::Button>(list[i].name);
        fill.set_tooltip_text("单击填入：" + frame_brief(list[i].frame));
        fill.signal_clicked().connect([this, f = list[i].frame] { single_->load(f); });
        auto& remove = icon_button("close", "移除收藏");
        remove.add_css_class("canopy-flat");
        remove.signal_clicked().connect([this, i] {
            // Defer: this handler's button is destroyed by the rebuild.
            Glib::signal_idle().connect_once([this, i] {
                settings_.remove_favorite(i);
                rebuild_favorites();
            });
        });
        chip.append(fill);
        chip.append(remove);
        favorites_.append(chip);
    }
    favorites_empty_.set_visible(list.empty());
}

void TxPane::rebuild_recent() {
    while (auto* child = recent_list_.get_first_child())
        recent_list_.remove(*child);
    recent_list_.append(label("最近发送", "canopy-section"));
    if (settings_.recent().empty())
        recent_list_.append(label("暂无发送记录", "canopy-muted"));
    for (auto& f : settings_.recent()) {
        auto& item = *Gtk::make_managed<Gtk::Button>();
        auto& l = label(frame_brief(f), "canopy-mono");
        l.set_ellipsize(Pango::EllipsizeMode::END);
        l.set_max_width_chars(48);
        item.set_child(l);
        item.add_css_class("canopy-flat");
        item.signal_clicked().connect([this, f] {
            single_->load(f);
            recent_.popdown();
        });
        recent_list_.append(item);
    }
}

void TxPane::edit_slot(int slot, const std::optional<CanFrame>& frame) {
    auto s = session_.snapshot();
    editing_slot_ = slot;
    text(editor_title_, std::format("槽位 {}", slot));
    auto& cfg = s.slots.at(slot).cfg;
    if (frame)
        periodic_->load(*frame);
    else if (cfg.period_us) {
        periodic_->load(cfg.frame);
        period_.set_value(cfg.period_us / 1000.);
    }
    text(hint_, "");
    editor_reveal_.set_reveal_child(true);
    open_.set_active(true);
    tabs_.set_visible_child("periodic");
    layout();
    periodic_->focus_data();
}

void TxPane::close_editor() {
    editing_slot_ = -1;
    editor_reveal_.set_reveal_child(false);
}

void TxPane::layout() {
    tabs_.set_visible(open_.get_active());
    split_.set_position(!open_.get_active()                          ? 10000
                        : tabs_.get_visible_child_name() == "single" ? 470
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
    for (int i = 0; i < slot_count; ++i)
        if (!s.slots[i].cfg.period_us) {
            edit_slot(i, frame);
            return;
        }
    text(hint_, "8 个槽位已用满，请先删除一个任务");
}

void TxPane::update(const SessionSnapshot& s) {
    text(engine_, s.mcu_scheduler ? "设备端定时" : "主机定时");
    pill(engine_, s.mcu_scheduler ? "wisp" : "warn");
    engine_.set_tooltip_text(s.mcu_scheduler
                                 ? "由适配器的硬件定时器发送，不受电脑负载影响。断开连接或停止总线时自动停发。"
                                 : "由电脑定时发送，精度受系统调度影响。使用 WispCAN 可获得硬件定时。");
    int configured = int(std::ranges::count_if(s.slots, [](auto& slot) { return slot.cfg.period_us > 0; }));
    int running = int(std::ranges::count_if(s.slots, &SlotState::active));
    text(usage_, running ? std::format("{} / {} 运行中", running, configured)
                         : std::format("已配置 {} / {}", configured, slot_count));
    bool active = active_slots(s);
    stop_.set_sensitive(active);
    style(stop_, "canopy-danger", active);
    add_slot_.set_sensitive(s.connected && !upgrading(s) && configured < slot_count);
    single_->update(s);
    periodic_->update(s);
    for (int i = 0; i < slot_count; ++i)
        rows_[i]->update(s, s.slots[i]);
    if (configured < slot_count && hint_.get_text().raw().starts_with("8 个"))
        text(hint_, "");
    if (auto page = tabs_.get_page(*tabs_.get_child_by_name("periodic")))
        if (page->get_needs_attention() != active)
            page->set_needs_attention(active);
}
} // namespace canopy::ui
