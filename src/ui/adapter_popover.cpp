#include "canopy/ui/adapter_popover.h"
#include "widgets.h"
#include <gtkmm/stringlist.h>

namespace canopy::ui {
namespace {
constexpr uint32_t nominal[] = {10000, 20000, 50000, 100000, 125000, 250000, 500000, 800000, 1000000},
                   data[] = {1000000, 2000000, 4000000, 5000000, 8000000};
constexpr double nominal_points[] = {0, 0.875, 0.8, 0.75}, data_points[] = {0, 0.75, 0.8};
}
AdapterPopover::AdapterPopover(CanopySession& session)
    : session_(session), nominal_({"10 kbit/s", "20 kbit/s", "50 kbit/s", "100 kbit/s",
                                   "125 kbit/s", "250 kbit/s", "500 kbit/s", "800 kbit/s", "1 Mbit/s"}),
      data_({"1 Mbit/s", "2 Mbit/s", "4 Mbit/s", "5 Mbit/s", "8 Mbit/s"}),
      nominal_sp_({"自动 (FD 87.5%)", "87.5%", "80%", "75%"}), data_sp_({"自动 (75%)", "75%", "80%"}) {
    auto& panel = box(10, Gtk::Orientation::VERTICAL);
    panel.set_margin(10);
    panel.set_size_request(335, -1);
    panel.append(label("适配器与总线设置", "canopy-heading"));
    auto& adapters = box();
    adapter_.set_hexpand(true);
    adapters.append(adapter_);
    adapters.append(refresh_);
    panel.append(adapters);
    auto field = [&](const char* name, Gtk::Widget& input) {
        auto& row = box();
        auto& title = label(name);
        title.set_hexpand(true);
        row.append(title);
        row.append(input);
        panel.append(row);
    };
    nominal_.set_selected(8);
    data_.set_selected(3);
    fd_.set_active(true);
    field("仲裁波特率", nominal_);
    field("仲裁采样点", nominal_sp_);
    field("CAN FD", fd_);
    field("数据波特率", data_);
    field("数据采样点", data_sp_);
    auto& opts = box(15);
    opts.append(listen_);
    opts.append(loop_);
    panel.append(opts);
    actual_.add_css_class("canopy-muted");
    actual_.set_wrap(true);
    actual_.set_max_width_chars(40);
    panel.append(actual_);
    panel.append(connect_);
    connect_.add_css_class("canopy-primary");
    set_child(panel);
    refresh_.signal_clicked().connect([this] { enumerate(); });
    adapter_.property_selected().signal_changed().connect([this] { update(session_.snapshot()); });
    fd_.property_active().signal_changed().connect([this] { update(session_.snapshot()); });
    connect_.signal_clicked().connect([this] {
        if (session_.snapshot().connected)
            session_.disconnect();
        else {
            auto index = adapter_.get_selected();
            if (index >= list_.size())
                return;
            CanBitrateConfig cfg{nominal[nominal_.get_selected()], data[data_.get_selected()],
                                 fd_.get_active(), listen_.get_active(), loop_.get_active(),
                                 nominal_points[nominal_sp_.get_selected()], data_points[data_sp_.get_selected()]};
            if (list_[index].kind == BackendKind::Slcan)
                cfg.nominal_sample_point = cfg.data_sample_point = 0;
            if (!session_.connect(list_[index].id, cfg)) {
                update(session_.snapshot());
                return;
            }
        }
        popdown();
    });
}
void AdapterPopover::open() {
    enumerate();
    popup();
}
void AdapterPopover::enumerate() {
    auto s = session_.snapshot();
    if (upgrading(s))
        return;
    auto i = adapter_.get_selected();
    auto id = s.connected ? s.adapter.id : i < list_.size() ? list_[i].id : "";
    list_ = session_.enumerate_adapters();
    std::vector<Glib::ustring> names;
    unsigned selected = 0;
    for (auto& d : list_) {
        if (d.id == id)
            selected = names.size();
        std::string prefix = d.kind == BackendKind::UsbWispNative ? "WispNative · "
                             : d.kind == BackendKind::Slcan       ? "SLCAN · "
                             : d.kind == BackendKind::SocketCan   ? "SocketCAN · "
                             : d.kind == BackendKind::UsbGsUsb    ? "USB · "
                                                                  : "";
        names.emplace_back(prefix + d.display_name);
    }
    if (list_.empty())
        names.emplace_back("未检测到 CAN 适配器");
    adapter_.set_model(Gtk::StringList::create(names));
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
    auto& c = s.config;
    text(actual_, !s.connected ? s.banner
                  : s.adapter.kind == BackendKind::Slcan
                      ? std::format("SLCAN · {:g} Mbit/s", c.nominal_bitrate / 1e6) +
                            (c.fd ? std::format(" / {:g} Mbit/s FD", c.data_bitrate / 1e6) : "")
                  : s.adapter.kind == BackendKind::SocketCan
                      ? "SocketCAN 波特率由系统配置"
                      : std::format("实际速率 · {:g} Mbit/s ({:g}%)", c.nominal_bitrate / 1e6,
                                    c.nominal_sample_point * 100) +
                            (c.fd ? std::format(" / {:g} Mbit/s ({:g}%)", c.data_bitrate / 1e6,
                                                c.data_sample_point * 100) : ""));
    actual_.set_visible(!actual_.get_text().empty());
}
} // namespace canopy::ui
