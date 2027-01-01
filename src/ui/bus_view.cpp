#include "canopy/ui/bus_view.h"
#include "theme.h"
#include "tx_pane.h"
#include "widgets.h"
#include <glibmm/main.h>
#include <giomm/menu.h>
#include <giomm/liststore.h>
#include <giomm/simpleactiongroup.h>
#include <glibmm/datetime.h>
#include <gtk/gtk.h>
#include <gtkmm/adjustment.h>
#include <gtkmm/columnviewcolumn.h>
#include <gtkmm/filefilter.h>
#include <gtkmm/gestureclick.h>
#include <gtkmm/listitem.h>
#include <gtkmm/overlay.h>
#include <gtkmm/root.h>
#include <gtkmm/signallistitemfactory.h>
#include <gtkmm/version.h>
#include <gtkmm/window.h>
#include <chrono>
#include <fstream>

namespace canopy::ui {
namespace {
std::string source(const CanFrame& f) {
    switch (f.source) {
    case FrameSource::HostTx:
        return "TX";
    case FrameSource::McuSlot:
        return std::format("周期 #{}", f.slot_index);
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
    auto& palette = byte_palette(dark);
    auto now = now_us();
    std::string result;
    for (unsigned i = 0; i < r.latest.dlc; ++i) {
        if (i)
            result += ' ';
        auto age = (now - r.byte_changed_us[i]) / 200000;
        if (age < 4)
            result += std::format("<span background=\"{}\" foreground=\"{}\" weight=\"{}\">{:02X}</span>",
                                  palette.background[age], palette.foreground, age < 2 ? 700 : 500,
                                  r.latest.data[i]);
        else
            result += std::format("{:02X}", r.latest.data[i]);
    }
    return result;
}
std::string period_text(double ms) {
    return ms <= 0 ? "—" : ms < 1000 ? std::format("{:.1f} ms", ms) : std::format("{:.2f} s", ms / 1000);
}
std::string decode(const CanFrame& f) {
    return default_device_registry().decode_frame_detail(f);
}
std::string csv_field(std::string value) {
    if (value.find_first_of(",\"\n") == std::string::npos)
        return value;
    for (size_t i = 0; (i = value.find('"', i)) != std::string::npos; i += 2)
        value.insert(i, 1, '"');
    return '"' + value + '"';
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
            return trace ? "—" : period_text(row.period_ms);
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
BusView::BusView(CanopySession& session, AppSettings& settings, BusViewHooks hooks)
    : Gtk::Box(Gtk::Orientation::VERTICAL), session_(session), hooks_(std::move(hooks)),
      model_(Gio::ListStore<FrameItem>::create()), selection_(Gtk::SingleSelection::create(model_)),
      table_(selection_) {
    auto& toolbar = box(8);
    toolbar.add_css_class("canopy-toolbar");
    auto& modes = box(0);
    modes.add_css_class("canopy-modes");
    stream_.set_group(aggregate_);
    aggregate_.set_active(true);
    aggregate_.set_name("bus-aggregate");
    stream_.set_name("bus-stream");
    aggregate_.set_tooltip_text("每个 CAN ID 一行，显示最新数据、计数和周期");
    stream_.set_tooltip_text("按时间顺序显示每一帧");
    modes.append(aggregate_);
    modes.append(stream_);
    toolbar.append(modes);
    search_.set_hexpand(true);
    search_.set_placeholder_text("过滤：ID、来源或解析结果");
    search_.set_name("bus-search");
    toolbar.append(search_);
    cached_.add_css_class("canopy-pill-warn");
    cached_.set_name("bus-cached");
    toolbar.append(cached_);
    notice_.add_css_class("canopy-pill-ok");
    notice_.set_visible(false);
    toolbar.append(notice_);
    for (auto [button, icon_name, tip, name] :
         {std::tuple<Gtk::Button*, const char*, const char*, const char*>{&pause_, "pause", "暂停显示（空格）", "bus-pause"},
          {&clear_, "trash", "清空记录（Ctrl+L）", "bus-clear"},
          {&detail_, "sidebar", "帧详情（Ctrl+I）", "bus-detail"}}) {
        set_icon(*button, icon_name);
        button->set_tooltip_text(tip);
        button->set_name(name);
        button->add_css_class("canopy-icon-button");
        toolbar.append(*button);
    }
    auto& monitor = box(0, Gtk::Orientation::VERTICAL);
    monitor.append(toolbar);
    make_columns();
    scroll_.set_child(table_);
    auto& canvas = *Gtk::make_managed<Gtk::Overlay>();
    canvas.add_css_class("canopy-surface");
    canvas.set_child(scroll_);

    // Empty states: onboarding while offline, a short status line otherwise.
    auto& onboarding = box(10, Gtk::Orientation::VERTICAL);
    onboarding.set_name("bus-onboarding");
    onboarding.set_halign(Gtk::Align::CENTER);
    onboarding.set_valign(Gtk::Align::CENTER);
    onboarding.set_size_request(460, -1);
    auto& art = icon("bus", 40);
    art.add_css_class("canopy-target");
    onboarding.append(art);
    auto& title = label("连接一个 CAN 适配器", "canopy-empty-title");
    title.set_halign(Gtk::Align::CENTER);
    onboarding.append(title);
    auto& supported = label("支持 WispCAN、candleLight / gs_usb、CANable (SLCAN) 和 SocketCAN", "canopy-muted");
    supported.set_halign(Gtk::Align::CENTER);
    supported.set_wrap(true);
    supported.set_justify(Gtk::Justification::CENTER);
    onboarding.append(supported);
    adapter_list_.add_css_class("canopy-adapter-list");
    adapter_list_.set_margin_top(8);
    onboarding.append(adapter_list_);
    no_adapter_.set_text("未检测到适配器，请插入后点击“重新扫描”");
    no_adapter_.add_css_class("canopy-muted");
    no_adapter_.set_halign(Gtk::Align::CENTER);
    onboarding.append(no_adapter_);
    auto& more = box(8);
    more.set_halign(Gtk::Align::CENTER);
    auto& rescan = *Gtk::make_managed<Gtk::Button>("重新扫描");
    rescan.set_name("bus-rescan");
    rescan.signal_clicked().connect([this] {
        if (hooks_.rescan)
            hooks_.rescan();
    });
    auto& settings_button = *Gtk::make_managed<Gtk::Button>("连接设置…");
    settings_button.set_name("bus-open-connect");
    settings_button.signal_clicked().connect([this] {
        if (hooks_.open_connect)
            hooks_.open_connect();
    });
    more.append(rescan);
    more.append(settings_button);
    onboarding.append(more);
#if CANOPY_ENABLE_VIRTUAL_ADAPTERS
    auto& demo = label("也可以选择 Virtual WispCAN FD (Demo) 体验虚拟总线", "canopy-muted");
    demo.set_halign(Gtk::Align::CENTER);
    onboarding.append(demo);
#endif
    empty_state_.add(onboarding, "connect");
    auto& status = box(7, Gtk::Orientation::VERTICAL);
    status.set_valign(Gtk::Align::CENTER);
    status.set_can_target(false);
    auto& illustration = icon("bus", 26);
    illustration.add_css_class("canopy-target");
    status.append(illustration);
    empty_.add_css_class("canopy-muted");
    empty_.set_name("bus-empty-text");
    status.append(empty_);
    empty_state_.add(status, "message");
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
    decoded_.set_wrap(true);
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
    tx_ = Gtk::make_managed<TxPane>(session_, settings, split_);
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
    action("send", "填入发送区", [this] { tx_->compose(context_frame_, false); });
    action("schedule", "创建周期任务", [this] { tx_->compose(context_frame_, true); });
    action("bind", "添加为设备…", [this] {
        if (hooks_.bind)
            hooks_.bind(context_frame_);
    });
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
        set_icon(pause_, pause_.get_active() ? "play" : "pause");
        pause_.set_tooltip_text(pause_.get_active() ? "继续显示（空格）" : "暂停显示（空格）");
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
    const char* names[] = {"时间", "来源", "CAN ID", "标志", "DLC", "数据", "计数", "周期", "解析"};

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
    // Reserve enough room for eight classic bytes with the inspector open and 16 FD bytes without it.
    constexpr int full[] = {119, 92, 130, 74, 50, 390, 66, 86, 181};
    constexpr int narrow[] = {109, 86, 80, 74, 48, 204, 56, 84, 136};
    auto model = table_.get_columns();
    for (unsigned i = 0; i < model->get_n_items(); ++i) {
        auto column = std::dynamic_pointer_cast<Gtk::ColumnViewColumn>(model->get_object(i));
        int width = column->get_fixed_width();
        if (width < 0 || width == full[i] || width == narrow[i])
            column->set_fixed_width(detail_.get_active() ? narrow[i] : full[i]);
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
                                f.extended ? "扩展帧" : "标准帧", source(f), flags(f), f.dlc, f.timestamp_us));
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
    constexpr size_t max_trace_view = 2000;
    if (cursor_ >= s.trace_sequence)
        return;
    auto window = std::min<uint64_t>(max_trace_view, s.trace_size);
    auto before_window = s.trace_sequence - window;
    auto frames = session_.trace_since(std::max(cursor_, before_window), s);
    cursor_ = s.trace_sequence;
    uint64_t seq = cursor_ - frames.size();
    auto adj = scroll_.get_vadjustment();
    bool follow = adj->get_upper() - adj->get_page_size() - adj->get_value() < 4;
    unsigned remove = 0;
    while (!items_.empty() && items_.front()->row.count <= before_window) {
        if (matches(items_.front()))
            ++remove;
        items_.pop_front();
    }
    if (remove)
        model_->splice(0, remove, {});
    std::vector<Item> added;
    added.reserve(frames.size());
    for (auto& f : frames) {
        auto item = Glib::make_refptr_for_instance(new FrameItem);
        item->trace = true;
        item->row.latest = f;
        item->row.count = ++seq;
        default_device_registry().decode_frame_summary(f, item->row.decoded_summary);
        items_.push_back(item);
        if (matches(item))
            added.push_back(item);
    }
    if (!added.empty()) {
        model_->splice(model_->get_n_items(), 0, added);
        if (follow && table_.get_mapped()) {
#if GTKMM_CHECK_VERSION(4, 12, 0)
            table_.scroll_to(model_->get_n_items() - 1);
#elif GTK_CHECK_VERSION(4, 12, 0)
            gtk_column_view_scroll_to(table_.gobj(), model_->get_n_items() - 1, nullptr, GTK_LIST_SCROLL_NONE, nullptr);
#endif
        }
    }
}
void BusView::set_adapters(const std::vector<AdapterDescriptor>& list, const std::optional<ConnectionPreset>& last) {
    std::vector<std::string> ids;
    for (auto& d : list)
        ids.push_back(d.id + "\n" + d.display_name + (last && last->adapter_id == d.id ? "\n*" : ""));
    if (ids == adapter_ids_)
        return;
    adapter_ids_ = std::move(ids);
    while (auto* child = adapter_list_.get_first_child())
        adapter_list_.remove(*child);
    int index = 0;
    for (auto& d : list) {
        auto& row = box(10);
        row.add_css_class("canopy-adapter-row");
        row.append(icon("adapter", 18));
        auto& names = box(1, Gtk::Orientation::VERTICAL);
        names.set_hexpand(true);
        auto& name = label(d.kind == BackendKind::VirtualWispCanFd ? "Virtual WispCAN FD (Demo)" : d.display_name);
        name.set_ellipsize(Pango::EllipsizeMode::END);
        names.append(name);
        std::string kind = d.kind == BackendKind::UsbWispNative ? "WispNative"
                           : d.has_wisp_ext                      ? "WispCAN · gs_usb"
                           : d.kind == BackendKind::Slcan        ? "SLCAN 串口"
                           : d.kind == BackendKind::SocketCan    ? "SocketCAN"
                                                                 : "gs_usb";
        if (last && last->adapter_id == d.id) {
            auto& c = last->config;
            kind += std::format(" · 上次 {}{}", rate_text(c.nominal_bitrate),
                                c.fd ? " / " + rate_text(c.data_bitrate) + " FD" : "");
        }
        names.append(label(kind, "canopy-muted"));
        row.append(names);
        auto& go = *Gtk::make_managed<Gtk::Button>("连接");
        go.set_name(std::format("quick-connect-{}", index++).c_str());
        go.set_valign(Gtk::Align::CENTER);
        if (index == 1)
            go.add_css_class("canopy-primary");
        go.signal_clicked().connect([this, id = d.id] {
            if (hooks_.connect_to)
                hooks_.connect_to(id);
        });
        row.append(go);
        adapter_list_.append(row);
    }
    adapter_list_.set_visible(!list.empty());
    no_adapter_.set_visible(list.empty());
}
void BusView::focus_search() {
    search_.grab_focus();
}
void BusView::toggle_pause() {
    if (pause_.get_sensitive() && connected_)
        pause_.set_active(!pause_.get_active());
}
void BusView::clear() {
    if (clear_.get_sensitive())
        clear_.activate();
}
void BusView::toggle_detail() {
    detail_.set_active(!detail_.get_active());
}
void BusView::export_trace() {
    auto* parent = dynamic_cast<Gtk::Window*>(get_root());
    if (!parent || export_dialog_ || !session_.snapshot().trace_size)
        return;
    export_dialog_ = Gtk::FileDialog::create();
    export_dialog_->set_title("导出记录");
    export_dialog_->set_initial_name("canopy-" + Glib::DateTime::create_now_local().format("%Y%m%d-%H%M%S").raw() +
                                     ".csv");
    auto filters = Gio::ListStore<Gtk::FileFilter>::create();
    auto csv = Gtk::FileFilter::create();
    csv->set_name("CSV 表格 (*.csv)");
    csv->add_suffix("csv");
    filters->append(csv);
    auto log = Gtk::FileFilter::create();
    log->set_name("candump 日志 (*.log)");
    log->add_suffix("log");
    filters->append(log);
    export_dialog_->set_filters(filters);
    export_dialog_->save(*parent, sigc::mem_fun(*this, &BusView::exported));
}
void BusView::exported(const Glib::RefPtr<Gio::AsyncResult>& result) {
    auto dialog = std::move(export_dialog_);
    std::string message;
    try {
        auto file = dialog->save_finish(result);
        if (!file || file->get_path().empty())
            return;
        auto path = file->get_path();
        bool candump = path.size() >= 4 && Glib::ustring(path.substr(path.size() - 4)).lowercase() == ".log";
        auto frames = session_.trace();
        std::ofstream out(path, std::ios::binary | std::ios::trunc);
        size_t written = 0;
        if (!candump)
            out << "time_s,source,id,extended,fd,brs,rtr,dlc,data,decoded\n";
        std::string summary;
        for (auto& f : frames) {
            if (candump) {
                if (f.error)
                    continue;
                out << std::format("({:.6f}) can0 {}\n", f.timestamp_us / 1e6, encode_frame(f));
            } else {
                summary.clear();
                default_device_registry().decode_frame_summary(f, summary);
                out << std::format("{:.6f},{},{},{},{},{},{},{},{},{}\n", f.timestamp_us / 1e6, csv_field(source(f)),
                                   can_id(f), int(f.extended), int(f.fd), int(f.brs), int(f.rtr), f.dlc, payload(f),
                                   csv_field(summary));
            }
            ++written;
        }
        out.close();
        message = out ? std::format("已导出 {} 帧", written) : "导出失败：无法写入文件";
    } catch (const Glib::Error& e) {
        if (e.code() == GTK_DIALOG_ERROR_DISMISSED)
            return;
        message = "导出失败";
    }
    text(notice_, message);
    notice_.set_visible(true);
    notice_timer_.disconnect();
    notice_timer_ = Glib::signal_timeout().connect_seconds(
        [this] {
            notice_.set_visible(false);
            return false;
        },
        4);
}
void BusView::update(const SessionSnapshot& s) {
    connected_ = s.connected;
    clear_.set_sensitive(!upgrading(s));
    pause_.set_sensitive(s.connected);
    tx_->update(s);
    if (epoch_ != s.capture_epoch) {
        epoch_ = s.capture_epoch;
        cursor_ = 0;
        items_.clear();
        model_->remove_all();
        pause_.set_active(false);
    }
    if (pause_.get_active())
        text(cached_, std::format("已暂停 · {} 帧待显示", s.trace_sequence - frozen_));
    else if (stream_.get_active())
        trace(s);
    else {
        aggregate(s);
        inspect(); // Aggregate items change in place; trace items are immutable.
    }
    cached_.set_visible(pause_.get_active());
    text(empty_, filter_.empty() ? "等待 CAN 帧…" : "无匹配帧");
    bool offline = !s.connected && !upgrading(s);
    auto page = offline ? "connect" : "message";
    if (empty_state_.get_visible_child_name() != page)
        empty_state_.set_visible_child(page);
    empty_state_.set_can_target(offline);
    // Keep a finished capture readable after disconnecting; onboarding only replaces an empty table.
    empty_state_.set_visible(!model_->get_n_items());
}
} // namespace canopy::ui
