#include "canopy/ui/devices_view.h"
#include "canopy/ui/add_device_dialog.h"
#include "canopy/ui/modal_dialog.h"
#include "canopy/ui/window_manager.h"
#include "widgets.h"
#include <gtkmm/scrolledwindow.h>
#include <ranges>

namespace canopy::ui {
namespace {
void bind_candidate(CanopySession& session, const DiscoveryCandidate& candidate) {
    if (candidate.family_id == "damiao") {
        auto cfg = *std::static_pointer_cast<const DamiaoBindConfig>(candidate.bind_config);
        cfg.control_period_us = 1000;
        session.bind_device(candidate.family_id, candidate.default_name, cfg);
    } else {
        session.bind_discovery(candidate);
    }
}
} // namespace
DevicesView::DevicesView(CanopySession& session, ModalDialogHost& modal, WindowManager& windows,
                         DeviceUiRegistry registry)
    : Gtk::Box(Gtk::Orientation::VERTICAL), session_(session), modal_host_(modal),
      window_manager_(windows), registry_(std::move(registry)) {
    auto& toolbar = box();
    toolbar.add_css_class("canopy-toolbar");
    add_.add_css_class("canopy-primary");
    add_.set_name("devices-add");
    toolbar.append(add_);
    auto& stop = box(6);
    stop.append(icon("estop"));
    stop.append(label("急停"));
    estop_.set_child(stop);
    estop_.add_css_class("canopy-estop");
    estop_.set_name("devices-estop");
    estop_.set_tooltip_text("失能全部电机并停止周期发送");
    estop_.set_hexpand(true);
    estop_.set_halign(Gtk::Align::END);
    estop_.signal_clicked().connect([this] {
        session_.trigger_estop();
        update(session_.snapshot());
    });
    toolbar.append(estop_);
    append(toolbar);

    auto& notice = box(8, Gtk::Orientation::VERTICAL);
    notice.add_css_class("canopy-banner-info");
    notice.set_margin(12);
    auto& heading = box();
    message_.set_name("discovery-message");
    expand(message_);
    heading.append(message_);
    auto& info = *Gtk::make_managed<Gtk::Image>();
    info.set_from_icon_name("canopy-info-symbolic");
    info.set_tooltip_text("仅根据总线上的反馈帧识别，不会发送探测帧；添加后电机默认处于失能状态。");
    heading.append(info);
    all_.set_name("discovery-add-all");
    heading.append(all_);
    notice.append(heading);
    auto& strip = *Gtk::make_managed<Gtk::ScrolledWindow>();
    strip.set_policy(Gtk::PolicyType::AUTOMATIC, Gtk::PolicyType::NEVER);
    strip.set_child(quick_);
    notice.append(strip);
    discovery_.set_child(notice);
    append(discovery_);
    add_.signal_clicked().connect(sigc::mem_fun(*this, &DevicesView::open_add_device_dialog));
    all_.signal_clicked().connect([this] {
        // Ambiguous IDs require an explicit model choice. Re-read bound state
        // after each binding: families may match multiple candidate keys.
        for (auto& c : unbound_) {
            if (c.ambiguous)
                continue;
            auto discoveries = session_.snapshot().discoveries;
            auto it = std::ranges::find(discoveries, c.key, &DiscoveryCandidate::key);
            if (it != discoveries.end() && !it->bound)
                bind_candidate(session_, c);
        }
        update(session_.snapshot());
    });
    empty_.set_margin(40);
    empty_.add_css_class("canopy-muted");
    append(empty_);
    list_.set_valign(Gtk::Align::START);
    list_.set_margin(12);
    list_.set_hexpand(true);
    auto& scroll = *Gtk::make_managed<Gtk::ScrolledWindow>();
    scroll.set_policy(Gtk::PolicyType::NEVER, Gtk::PolicyType::AUTOMATIC);
    scroll.set_vexpand(true);
    scroll.set_child(list_);
    append(scroll);
}
void DevicesView::open_add_device_dialog() {
    auto* catalog = Gtk::make_managed<AddDeviceCatalogView>(
        registry_, [this](std::string_view family) { open_form(family); });
    modal_host_.open(*catalog, {.title = "添加设备", .subtitle = "选择电机品牌进入配置", .width = 760,
                                .on_focus_initial = [catalog] { catalog->focus_initial(); }});
}
bool DevicesView::open_form(std::string_view family, const CanFrame* frame) {
    auto* plugin = registry_.find(family);
    if (!plugin)
        return false;
    auto meta = plugin->brand_meta();
    auto* form = plugin->create_bind_form(session_, [this] { modal_host_.dismiss(); });
    if (frame && !form->prefill(*frame)) {
        delete form; // Not yet parented
        return false;
    }
    ModalDialogOptions opts{.title = "添加 " + meta.display_name, .subtitle = meta.subtitle,
                            .width = 460, .max_height = 540,
                            .on_focus_initial = [form] { form->focus_initial(); }};
    if (frame)
        modal_host_.open(*form, std::move(opts));
    else
        modal_host_.push(*form, std::move(opts));
    return true;
}
void DevicesView::prefill(const CanFrame& f) {
    std::vector<DiscoveryCandidate> candidates;
    session_.device_registry().probe_rx(f, candidates);
    for (const auto& candidate : candidates)
        if (open_form(candidate.family_id, &f))
            return;
    open_add_device_dialog();
}
void DevicesView::update(const SessionSnapshot& s) {
    auto next = s.discoveries | std::views::filter([&](const auto& c) { return s.connected && !c.bound; });
    if (!std::ranges::equal(next, unbound_, {}, &DiscoveryCandidate::key, &DiscoveryCandidate::key)) {
        unbound_.assign(next.begin(), next.end());
        while (auto* w = quick_.get_first_child())
            quick_.remove(*w);
        text(message_, std::format("发现 {} 个设备", unbound_.size()));
        for (auto& c : unbound_) {
            auto& b = *Gtk::make_managed<Gtk::Button>(c.label);
            b.signal_clicked().connect([this, c] {
                bind_candidate(session_, c);
                update(session_.snapshot());
            });
            quick_.append(b);
        }
        all_.set_sensitive(std::ranges::any_of(unbound_, [](auto& c) { return !c.ambiguous; }));
        discovery_.set_reveal_child(!unbound_.empty());
    }
    discovery_.set_sensitive(!upgrading(s));
    add_.set_sensitive(!upgrading(s));
    empty_.set_visible(s.devices.empty());
    text(empty_, s.connected ? "尚未添加设备。点击“添加设备”，或等待总线上的电机反馈帧"
                             : "连接适配器后，总线上的电机会自动出现在这里");
    estop_.set_sensitive(s.connected && s.channel_started);
    style(estop_, "canopy-estop-armed", std::ranges::any_of(s.devices, &DeviceInstanceSnapshot::enabled));
    std::erase_if(cards_, [&](auto& pair) {
        if (std::ranges::find(s.devices, pair.first, &DeviceInstanceSnapshot::instance_id) != s.devices.end())
            return false;
        list_.remove(*pair.second);
        return true;
    });
    for (auto& m : s.devices) {
        auto plugin = registry_.find(m.family_id);
        if (!plugin)
            continue;
        auto& card = cards_[m.instance_id];
        if (!card) {
            card = plugin->create_card(session_, m);
            card->set_hexpand(true);
            card->detail_requested.connect([this, id = m.instance_id] {
                window_manager_.open_device_detail(id, session_.snapshot());
            });
            list_.append(*card);
        }
        card->update(s, m);
    }
}
} // namespace canopy::ui
