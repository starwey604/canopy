#include "canopy/ui/adapter_popover.h"
#include "widgets.h"
#include <gtkmm/eventcontrollerkey.h>
#include <gtkmm/stringlist.h>

namespace canopy::ui {
namespace {
constexpr uint32_t nominal[] = {10000, 20000, 50000, 100000, 125000, 250000, 500000, 800000, 1000000},
                   data[] = {1000000, 2000000, 4000000, 5000000, 8000000};
constexpr double nominal_points[] = {0, 0.875, 0.8, 0.75}, data_points[] = {0, 0.75, 0.8};
template <class T, size_t N> unsigned index_of(const T (&values)[N], T value, unsigned fallback) {
    for (unsigned i = 0; i < N; ++i)
        if (values[i] == value)
            return i;
    return fallback;
}
std::string adapter_name(const AdapterDescriptor& d) {
    std::string prefix = d.kind == BackendKind::UsbWispNative ? "WispNative · "
                         : d.kind == BackendKind::Slcan       ? "SLCAN · "
                         : d.kind == BackendKind::SocketCan   ? "SocketCAN · "
                         : d.kind == BackendKind::UsbGsUsb    ? "USB · "
                                                              : "";
    return prefix + d.display_name;
}
} // namespace
AdapterPopover::AdapterPopover(CanopySession& session, AppSettings& settings)
    : session_(session), settings_(settings),
      nominal_({"10 kbit/s", "20 kbit/s", "50 kbit/s", "100 kbit/s", "125 kbit/s", "250 kbit/s", "500 kbit/s",
                "800 kbit/s", "1 Mbit/s"}),
      data_({"1 Mbit/s", "2 Mbit/s", "4 Mbit/s", "5 Mbit/s", "8 Mbit/s"}),
      nominal_sp_({"自动", "87.5%", "80%", "75%"}), data_sp_({"自动", "75%", "80%"}) {
    auto& panel = box(10, Gtk::Orientation::VERTICAL);
    panel.set_margin(12);
    panel.set_size_request(340, -1);
    panel.append(label("连接适配器", "canopy-heading"));
    auto& adapters = box(6);
    adapter_.set_hexpand(true);
    adapter_.set_name("adapter-list");
    adapters.append(adapter_);
    set_icon(refresh_, "refresh");
    refresh_.set_tooltip_text("重新扫描");
    refresh_.set_name("adapter-rescan");
    refresh_.add_css_class("canopy-icon-button");
    adapters.append(refresh_);
    panel.append(adapters);
    auto field = [&](const char* name, Gtk::Widget& input, const char* tip = nullptr) {
        auto& row = box();
        auto& title = label(name);
        title.set_hexpand(true);
        row.append(title);
        row.append(input);
        if (tip)
            row.set_tooltip_text(tip);
        panel.append(row);
    };
    field("仲裁段波特率", nominal_);
    field("仲裁段采样点", nominal_sp_, "自动：CAN FD 使用 87.5%，经典 CAN 按波特率选择");
    field("CAN FD", fd_);
    field("数据段波特率", data_);
    field("数据段采样点", data_sp_, "自动：75%");
    auto& opts = box(15);
    listen_.set_tooltip_text("只接收，不发送 ACK 和任何帧");
    loop_.set_tooltip_text("发送的帧只在适配器内部回环，不上总线");
    opts.append(listen_);
    opts.append(loop_);
    panel.append(opts);
    actual_.add_css_class("canopy-muted");
    actual_.set_wrap(true);
    actual_.set_max_width_chars(40);
    actual_.set_xalign(0);
    panel.append(actual_);
    panel.append(connect_);
    connect_.add_css_class("canopy-primary");
    connect_.set_name("adapter-connect");
    set_child(panel);
    // Avoid nested autohide grabs with inner Gtk::DropDown popovers on Win32;
    // MainWindow dismisses outside clicks and Escape closes here.
    set_autohide(false);
    auto keys = Gtk::EventControllerKey::create();
    keys->signal_key_pressed().connect(
        [this](guint key, guint, Gdk::ModifierType) {
            if (key != GDK_KEY_Escape)
                return false;
            popdown();
            return true;
        },
        false);
    add_controller(keys);
    CanBitrateConfig initial{.fd = true};
    if (auto& last = settings_.last_connection())
        initial = last->config;
    apply(initial);
    refresh_.signal_clicked().connect([this] { enumerate(); });
    adapter_.property_selected().signal_changed().connect([this] { update(session_.snapshot()); });
    fd_.property_active().signal_changed().connect([this] { update(session_.snapshot()); });
    connect_.signal_clicked().connect([this] {
        if (session_.snapshot().connected)
            session_.disconnect();
        else if (!connect_selected())
            return;
        popdown();
    });
}
void AdapterPopover::apply(const CanBitrateConfig& c) {
    nominal_.set_selected(index_of(nominal, c.nominal_bitrate, 8));
    data_.set_selected(index_of(data, c.data_bitrate, 3));
    nominal_sp_.set_selected(index_of(nominal_points, c.nominal_sample_point, 0));
    data_sp_.set_selected(index_of(data_points, c.data_sample_point, 0));
    fd_.set_active(c.fd);
    listen_.set_active(c.listen_only);
    loop_.set_active(c.loopback);
}
bool AdapterPopover::connect_selected() {
    auto index = adapter_.get_selected();
    if (index >= list_.size())
        return false;
    CanBitrateConfig cfg{nominal[nominal_.get_selected()], data[data_.get_selected()], fd_.get_active(),
                         listen_.get_active(), loop_.get_active(), nominal_points[nominal_sp_.get_selected()],
                         data_points[data_sp_.get_selected()]};
    if (list_[index].kind == BackendKind::Slcan)
        cfg.nominal_sample_point = cfg.data_sample_point = 0;
    if (!session_.connect(list_[index].id, cfg)) {
        update(session_.snapshot());
        return false;
    }
    settings_.set_last_connection({list_[index].id, cfg});
    return true;
}
bool AdapterPopover::connect_to(const std::string& id) {
    auto s = session_.snapshot();
    if (s.connected || upgrading(s))
        return false;
    auto it = std::ranges::find(list_, id, &AdapterDescriptor::id);
    if (it == list_.end())
        return false;
    adapter_.set_selected(unsigned(it - list_.begin()));
    update(s); // Apply backend constraints (SLCAN) before reading the fields.
    return connect_selected();
}
void AdapterPopover::open() {
    enumerate();
    popup();
    child_focus(Gtk::DirectionType::TAB_FORWARD);
}
void AdapterPopover::enumerate() {
    auto s = session_.snapshot();
    if (upgrading(s))
        return;
    auto i = adapter_.get_selected();
    auto last = settings_.last_connection();
    auto id = s.connected                ? s.adapter.id
              : i < list_.size()         ? list_[i].id
              : last                     ? last->adapter_id
                                         : "";
    list_ = session_.enumerate_adapters();
    std::vector<Glib::ustring> names;
    unsigned selected = 0;
    for (auto& d : list_) {
        if (d.id == id)
            selected = names.size();
        names.emplace_back(adapter_name(d));
    }
    if (list_.empty())
        names.emplace_back("未检测到 CAN 适配器");
    if (names != names_) {
        names_ = names;
        adapter_.set_model(Gtk::StringList::create(names));
    }
    if (adapter_.get_selected() != selected)
        adapter_.set_selected(selected);
    update(s);
}
void AdapterPopover::update(const SessionSnapshot& s) {
    bool edit = !s.connected && !upgrading(s);
    auto index = adapter_.get_selected();
    bool slcan = index < list_.size() && list_[index].kind == BackendKind::Slcan;
    bool fd_capable = !slcan || list_[index].supports_fd;
    if (edit && slcan) {
        loop_.set_active(false);
        if (!fd_capable)
            fd_.set_active(false);
    }
    adapter_.set_sensitive(edit && !list_.empty());
    refresh_.set_sensitive(edit);
    nominal_.set_sensitive(edit);
    nominal_sp_.set_sensitive(edit && !slcan);
    fd_.set_sensitive(edit && fd_capable);
    data_sp_.set_sensitive(edit && !slcan && fd_.get_active());
    data_.set_sensitive(edit && fd_.get_active());
    listen_.set_sensitive(edit);
    loop_.set_sensitive(edit && !slcan);
    connect_.set_sensitive(!upgrading(s) && (s.connected || !list_.empty()));
    const char* action = s.connected ? "断开" : "连接";
    if (connect_.get_label() != action)
        connect_.set_label(action);
    style(connect_, "canopy-primary", !s.connected);
    auto& c = s.config;
    text(actual_, !s.connected ? s.banner
                  : s.adapter.kind == BackendKind::Slcan
                      ? std::format("SLCAN · {:g} Mbit/s", c.nominal_bitrate / 1e6) +
                            (c.fd ? std::format(" / {:g} Mbit/s FD", c.data_bitrate / 1e6) : "")
                  : s.adapter.kind == BackendKind::SocketCan
                      ? "SocketCAN 的波特率由系统配置"
                      : std::format("实际速率 {:g} Mbit/s · 采样点 {:g}%", c.nominal_bitrate / 1e6,
                                    c.nominal_sample_point * 100) +
                            (c.fd ? std::format("\n数据段 {:g} Mbit/s · 采样点 {:g}%", c.data_bitrate / 1e6,
                                                c.data_sample_point * 100)
                                  : ""));
    actual_.set_visible(!actual_.get_text().empty());
}
} // namespace canopy::ui
