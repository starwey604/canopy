#include "canopy/ui/bus_view.h"
#include <gtkmm/root.h>
#include "tx_pane.h"
#include "widgets.h"
#include <giomm/menu.h>
#include <giomm/simpleactiongroup.h>
#include <gtkmm/gestureclick.h>
#include <gtkmm/signallistitemfactory.h>
#include <gtkmm/columnviewcolumn.h>
#include <gtkmm/listitem.h>
#include <gtkmm/overlay.h>
#include <gtkmm/adjustment.h>
#include <chrono>

namespace canopy::ui {
namespace {
std::string source(const CanFrame& f) {
    switch (f.source) {
    case FrameSource::HostTx:
        return "Host TX";
    case FrameSource::McuSlot:
        return std::format("MCU Slot {}", f.slot_index);
    case FrameSource::Error:
        return "ERR";
    default:
        return "RX";
    }
}
std::string flags(const CanFrame& f) {
    std::string out;
    if (f.fd)
        out += "FD ";
    if (f.brs)
        out += "BRS ";
    if (f.rtr)
        out += "RTR ";
    if (f.error)
        out += "ERR ";
    if (!out.empty())
        out.pop_back();
    return out.empty() ? "—" : out;
}
std::string id_text(const CanFrame& f) {
    return can_id(f) + (f.extended ? " EXT" : "");
}
uint64_t now_us() {
    using namespace std::chrono;
    return duration_cast<microseconds>(steady_clock::now().time_since_epoch()).count();
}
std::string highlight(const AggregatedFrameRow& r, bool dark) {
    constexpr const char* light_colors[] = {"#8AE2D2", "#B7ECE2", "#D2F4ED", "#E2F6F2"};
    constexpr const char* dark_colors[] = {"#11675F", "#18554F", "#1C4743", "#243E3D"};
    auto now = now_us();
    std::string result;
    for (unsigned i = 0; i < r.latest.dlc; ++i) {
        if (i)
            result += ' ';
        auto age = (now - r.byte_changed_us[i]) / 200000;
        if (age < 4)
            result += std::format("<span background=\"{}\" foreground=\"{}\" weight=\"{}\">{:02X}</span>",
                                  dark ? dark_colors[age] : light_colors[age], dark ? "#DEFFF8" : "#103935",
                                  age < 2 ? 700 : 500, r.latest.data[i]);
        else
            result += std::format("{:02X}", r.latest.data[i]);
    }
    return result;
}
std::string decode(const CanFrame& f) {
    static const DamiaoMitCodec codec;
    if (looks_like_damiao_feedback(f)) {
        auto t = *codec.decode_feedback(f);
        return std::format("达妙 MIT · #{}   状态 0x{:X}\n位置   {:+.3f} rad\n速度   {:+.2f} rad/s\n力矩   "
                           "{:+.2f} N·m\n温度   {} / {} °C",
                           t.motor_id, t.status, t.pos, t.vel, t.torque, t.t_mos, t.t_rotor);
    }
    if ((f.source == FrameSource::HostTx || f.source == FrameSource::McuSlot) && f.id <= 0x7ff &&
        !f.extended && !f.fd && f.dlc == 8) {
        if (auto t = codec.decode_command(f))
            return std::format("MIT 指令解析\n位置   {:+.3f} rad\n速度   {:+.2f} rad/s\nKp {:.1f}    Kd "
                               "{:.2f}\n力矩   {:+.2f} N·m",
                               t->p_des, t->v_des, t->kp, t->kd, t->t_ff);
        if (f.data[7] >= 252 && f.data[7] <= 254)
            return std::string("达妙 MIT · ") + (f.data[7] == 252   ? "使能"
                                                 : f.data[7] == 253 ? "失能"
                                                                    : "设零");
    }
    return {};
}
} // namespace
class FrameItem final : public Glib::Object {
public:
    FrameItem() : Glib::ObjectBase(typeid(FrameItem)), Glib::Object() {}
    AggregatedFrameRow row;
    bool trace{}, dark{};
    uint64_t fade_until{};
    sigc::signal<void()> changed;
    std::string value(int column) const {
        auto& f = row.latest;
        switch (column) {
        case 0:
            return std::format("{:.6f}", f.timestamp_us / 1e6);
        case 1:
            return source(f);
        case 2:
            return id_text(f);
        case 3:
            return flags(f);
        case 4:
            return std::to_string(f.dlc);
        case 5:
            return trace ? payload(f) : highlight(row, dark);
        case 6:
            return std::format("{}{}", trace ? "#" : "", row.count);
        case 7:
            return trace ? "—" : std::format("{:.1f}", row.period_ms);
        default:
            return row.decoded_summary;
        }
    }
};
namespace {
// Recycled cells listen only to their current row. No model replacement on a timer tick.
class Cell final : public Gtk::Label {
    int column_;
    sigc::connection connection_;
    std::string previous_;
    void render() {
        auto value = item->value(column_);
        if (value == previous_)
            return;
        previous_ = value;
        if (column_ == 5)
            set_markup(value);
        else
            set_text(value);
        if (column_ == 1) {
            auto src = item->row.latest.source;
            style(*this, "canopy-badge-rx", src == FrameSource::Rx);
            style(*this, "canopy-badge-tx", src == FrameSource::HostTx);
            style(*this, "canopy-badge-mcu", src == FrameSource::McuSlot);
            style(*this, "canopy-badge-err", src == FrameSource::Error);
        }
        if (column_ == 5 || column_ == 8 || column_ == 2)
            set_tooltip_text(get_text());
    }

public:
    Glib::RefPtr<FrameItem> item;
    explicit Cell(int column) : column_(column) {
        set_xalign(column == 4 || column == 6 || column == 7 ? 1 : 0);
        set_ellipsize(Pango::EllipsizeMode::END);
        if (column == 1) {
            set_halign(Gtk::Align::START);
            set_valign(Gtk::Align::CENTER);
        } else if (column != 8)
            add_css_class("canopy-mono");
        if (column == 2)
            add_css_class("canopy-id");
    }
    void unbind() {
        connection_.disconnect();
        item.reset();
    }
    void bind(Glib::RefPtr<FrameItem> current) {
        unbind();
        item = std::move(current);
        connection_ = item->changed.connect(sigc::mem_fun(*this, &Cell::render));
        render();
    }
};
} // namespace
BusView::BusView(CanopySession& session, std::function<void(const CanFrame&)> bind)
    : Gtk::Box(Gtk::Orientation::VERTICAL), session_(session), model_(Gio::ListStore<FrameItem>::create()),
      selection_(Gtk::SingleSelection::create(model_)), table_(selection_) {
    auto& toolbar = box(9);
    toolbar.add_css_class("canopy-toolbar");
    auto& modes = box(0);
    modes.add_css_class("canopy-modes");
    stream_.set_group(aggregate_);
    aggregate_.set_active(true);
    modes.append(aggregate_);
    modes.append(stream_);
    toolbar.append(modes);
    search_.set_hexpand(true);
    search_.set_placeholder_text("过滤 CAN ID、来源、标志或解析");
    toolbar.append(search_);
    cached_.add_css_class("canopy-muted");
    toolbar.append(cached_);
    toolbar.append(pause_);
    toolbar.append(clear_);
    toolbar.append(detail_);
    auto& monitor = box(0, Gtk::Orientation::VERTICAL);
    monitor.append(toolbar);
    make_columns();
    scroll_.set_child(table_);
    auto& canvas = *Gtk::make_managed<Gtk::Overlay>();
    canvas.add_css_class("canopy-surface");
    canvas.set_child(scroll_);
    empty_.add_css_class("canopy-muted");
    auto& illustration = icon("bus", 26);
    illustration.add_css_class("canopy-target");
    empty_state_.set_valign(Gtk::Align::CENTER);
    empty_state_.set_can_target(false);
    empty_state_.append(illustration);
    empty_state_.append(empty_);
    canvas.add_overlay(empty_state_);
    canvas.set_vexpand(true);
    top_.set_start_child(canvas);
    monitor.append(top_);
    auto& inspector = box(12, Gtk::Orientation::VERTICAL);
    inspector.set_margin(14);
    inspector.append(label("帧详情", "canopy-heading"));
    for (auto* l : {&metadata_, &grid_, &decoded_}) {
        l->set_xalign(0);
        l->set_selectable(true);
        l->add_css_class("canopy-mono");
        inspector.append(*l);
    }
    inspector_.add_css_class("canopy-inspector");
    inspector_.set_size_request(278, -1);
    inspector_.set_child(inspector);
    top_.set_end_child(inspector_);
    top_.set_resize_end_child(false);
    top_.set_shrink_end_child(false);
    top_.set_position(920);
    inspector_.hide();
    split_.set_start_child(monitor);
    split_.set_shrink_start_child(false);
    tx_ = Gtk::make_managed<TxPane>(session_, split_);
    split_.set_end_child(*tx_);
    split_.set_shrink_end_child(false);
    split_.set_position(460);
    split_.set_vexpand(true);
    append(split_);

    auto actions = Gio::SimpleActionGroup::create();
    auto menu = Gio::Menu::create();
    auto action = [&](const char* name, const char* title, auto callback) {
        actions->add_action(name, callback);
        menu->append(title, std::string("frame.") + name);
    };
    action("send", "发送到发送区", [this] { tx_->compose(context_frame_, false); });
    action("schedule", "创建周期任务", [this] { tx_->compose(context_frame_, true); });
    action("bind", "绑定为达妙电机", [this, bind] { bind(context_frame_); });
    table_.insert_action_group("frame", actions);
    menu_.set_menu_model(menu);
    menu_.set_parent(table_);
    menu_.set_has_arrow(false);
    auto click = Gtk::GestureClick::create();
    click->set_button(3);
    click->set_propagation_phase(Gtk::PropagationPhase::CAPTURE);
    click->signal_pressed().connect([this](int, double x, double y) { context(x, y); });
    table_.add_controller(click);
    detail_.signal_toggled().connect([this] {
        inspector_.set_visible(detail_.get_active());
        fit_columns();
        inspect();
    });
    selection_->property_selected_item().signal_changed().connect(sigc::mem_fun(*this, &BusView::inspect));
    search_.signal_changed().connect([this] {
        filter_ = search_.get_text().lowercase();
        refilter();
    });
    clear_.signal_clicked().connect([this] {
        session_.clear_frames();
        update(session_.snapshot());
    });
    pause_.signal_toggled().connect([this] {
        auto s = session_.snapshot();
        frozen_ = s.trace_sequence;
        update(s);
    });
    stream_.signal_toggled().connect([this] {
        items_.clear();
        model_->remove_all();
        cursor_ = 0;
        pause_.set_active(false);
        update(session_.snapshot());
    });
}
BusView::~BusView() {
    menu_.unparent();
}
void BusView::make_columns() {
    const char* names[] = {"时间 (s)",   "来源", "CAN ID",    "标志", "DLC",
                           "数据 (Hex)", "计数", "周期 (ms)", "解析"};

    for (int i = 0; i < 9; ++i) {
        auto factory = Gtk::SignalListItemFactory::create();
        factory->signal_setup().connect(
            [i](const Glib::RefPtr<Gtk::ListItem>& list) { list->set_child(*Gtk::make_managed<Cell>(i)); });
        factory->signal_bind().connect([](const Glib::RefPtr<Gtk::ListItem>& list) {
            static_cast<Cell*>(list->get_child())
                ->bind(std::dynamic_pointer_cast<FrameItem>(list->get_item()));
        });
        factory->signal_unbind().connect([](const Glib::RefPtr<Gtk::ListItem>& list) {
            static_cast<Cell*>(list->get_child())->unbind();
        });
        auto column = Gtk::ColumnViewColumn::create(names[i], factory);

        column->set_resizable(true);
        column->set_expand(i == 5 || i == 8);
        table_.append_column(column);
    }
    table_.set_show_row_separators(true);
    fit_columns();
}
void BusView::fit_columns() {
    // Reserve enough room for eight classic bytes with a panel open and 16 FD bytes without it.
    constexpr int full[] = {119, 101, 130, 74, 50, 390, 66, 82, 181};
    constexpr int narrow[] = {109, 100, 80, 74, 48, 204, 56, 80, 136};
    auto model = table_.get_columns();
    for (unsigned i = 0; i < model->get_n_items(); ++i) {
        auto column = std::dynamic_pointer_cast<Gtk::ColumnViewColumn>(model->get_object(i));
        int width = column->get_fixed_width();
        if (width < 0 || width == full[i] || width == narrow[i])
            column->set_fixed_width(compact_ || detail_.get_active() ? narrow[i] : full[i]);
    }
}
void BusView::context(double x, double y) {
    auto* hit = table_.pick(x, y);
    while (hit && hit != &table_ && !dynamic_cast<Cell*>(hit)) {
        // A badge or right-aligned number may leave padding inside the cell.
        if (auto* child = dynamic_cast<Cell*>(hit->get_first_child())) {
            hit = child;
            break;
        }
        hit = hit->get_parent();
    }
    auto* cell = dynamic_cast<Cell*>(hit);
    if (!cell || !cell->item)
        return;
    auto [found, pos] = model_->find(cell->item);
    if (!found)
        return;
    selection_->set_selected(pos);
    context_frame_ = cell->item->row.latest;
    menu_.set_pointing_to(Gdk::Rectangle(int(x), int(y), 1, 1));
    menu_.popup();
}
void BusView::inspect() {
    if (!detail_.get_active())
        return;
    auto item = std::dynamic_pointer_cast<FrameItem>(selection_->get_selected_item());
    if (!item) {
        text(metadata_, "请选择一行");
        text(grid_, "");
        text(decoded_, "");
        return;
    }
    auto& f = item->row.latest;
    text(metadata_, std::format("{} · {} · {}\n{}   {}   DLC {}\n{} µs", can_id(f), f.id,
                                f.extended ? "Ext" : "Std", source(f), flags(f), f.dlc, f.timestamp_us));
    std::string grid;
    for (int i = 0; i < f.dlc; ++i) {
        auto b = f.data[i];
        grid += std::format("B{:<2}  {:02X}  {}{}", i, b, b >= 32 && b <= 126 ? char(b) : '.',
                            i % 2 ? "\n" : "    ");
    }
    text(grid_, grid);
    text(decoded_, decode(f));
}
bool BusView::matches(const Item& item) const {
    if (filter_.empty())
        return true;
    auto& f = item->row.latest;
    Glib::ustring haystack =
        id_text(f) + " " + source(f) + " " + flags(f) + " " + item->row.decoded_summary;
    return haystack.lowercase().find(filter_) != Glib::ustring::npos;
}
void BusView::refilter() {
    std::vector<Item> visible;
    for (auto& item : items_)
        if (matches(item))
            visible.push_back(item);
    // Preserve selection and scroll anchor on ordinary aggregate updates.
    unsigned keep = 0;
    while (keep < visible.size() && keep < model_->get_n_items() && visible[keep] == model_->get_item(keep))
        ++keep;
    if (keep != visible.size() || keep != model_->get_n_items())
        model_->splice(keep, model_->get_n_items() - keep, {visible.begin() + keep, visible.end()});
    empty_state_.set_visible(visible.empty());
    inspect();
}
void BusView::aggregate(const SessionSnapshot& s) {
    auto* root = dynamic_cast<Gtk::Widget*>(get_root());
    bool dark = root && root->has_css_class("canopy-dark");
    bool added = items_.size() != s.rows.size();
    auto now = now_us();
    for (size_t i = 0; i < s.rows.size(); ++i) {
        bool fresh = i == items_.size();
        if (fresh)
            items_.push_back(Glib::make_refptr_for_instance(new FrameItem));
        auto& item = *items_[i];
        auto& next = s.rows[i];
        if (fresh || item.row.count != next.count ||
            item.row.latest.timestamp_us != next.latest.timestamp_us ||
            item.row.decoded_summary != next.decoded_summary) {
            item.row = next;
            item.fade_until = std::ranges::max(next.byte_changed_us) + 800000;
        } else if (!item.fade_until && item.dark == dark)
            continue;
        if (now >= item.fade_until)
            item.fade_until = 0;
        item.dark = dark;
        item.changed.emit();
    }
    if (added || !filter_.empty())
        refilter();
}
void BusView::trace(const SessionSnapshot& s) {
    if (cursor_ >= s.trace_sequence)
        return;
    auto frames = session_.trace_since(cursor_, s);
    cursor_ = s.trace_sequence;
    uint64_t seq = cursor_ - frames.size();
    unsigned remove = 0;
    while (!items_.empty() && items_.front()->row.count + s.trace_size <= cursor_) {
        if (matches(items_.front()))
            ++remove;
        items_.pop_front();
    }
    if (remove)
        model_->splice(0, remove, {});
    auto adj = scroll_.get_vadjustment();
    bool follow = adj->get_upper() - adj->get_page_size() - adj->get_value() < 4;
    std::vector<Item> added;
    for (auto& f : frames) {
        auto item = Glib::make_refptr_for_instance(new FrameItem);
        item->trace = true;
        item->row.latest = f;
        item->row.count = ++seq;
        if (looks_like_damiao_feedback(f))
            item->row.decoded_summary = std::format("Damiao #{}", f.data[0] & 15);
        items_.push_back(item);
        if (matches(item))
            added.push_back(item);
    }
    if (!added.empty()) {
        model_->splice(model_->get_n_items(), 0, added);
        if (follow && table_.get_mapped())
            table_.scroll_to(model_->get_n_items() - 1);
    }
}
void BusView::set_compact(bool compact) {
    compact_ = compact;
    fit_columns();
    tx_->set_compact(compact);
}
void BusView::update(const SessionSnapshot& s) {
    clear_.set_sensitive(!upgrading(s));
    tx_->update(s);
    if (epoch_ != s.capture_epoch) {
        epoch_ = s.capture_epoch;
        cursor_ = 0;
        items_.clear();
        model_->remove_all();
        pause_.set_active(false);
    }
    if (pause_.get_active())
        text(cached_, std::format("+{} 帧已缓存", s.trace_sequence - frozen_));
    else if (stream_.get_active())
        trace(s);
    else
        aggregate(s);
    cached_.set_visible(pause_.get_active());
    text(empty_, !s.connected      ? "从左上角连接适配器，或选择 Virtual WispCAN FD (Demo) 体验虚拟总线"
                 : filter_.empty() ? "等待 CAN 帧…"
                                   : "无匹配帧");
    empty_state_.set_visible(!model_->get_n_items());
    inspect();
}
} // namespace canopy::ui
