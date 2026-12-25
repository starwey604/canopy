#include "canopy/ui/devices_view.h"
#include <gtkmm/stackswitcher.h>
#include "widgets.h"
#include <gtkmm/scrolledwindow.h>
#include <ranges>

namespace canopy::ui {
DevicesView::DevicesView(CanopySession& session, DeviceUiRegistry registry)
    : Gtk::Box(Gtk::Orientation::VERTICAL), session_(session), registry_(std::move(registry)) {
    auto& toolbar = box();
    toolbar.add_css_class("canopy-toolbar");
    add_.add_css_class("canopy-primary");
    toolbar.append(add_);
    auto& stop = box(6);
    stop.append(icon("estop"));
    stop.append(label("电机急停 (全部失能)"));
    estop_.set_child(stop);
    estop_.add_css_class("canopy-estop");
    estop_.set_tooltip_text("失能所有绑定电机并停止周期发送");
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
    expand(message_);
    heading.append(message_);
    heading.append(all_);
    notice.append(heading);
    auto& strip = *Gtk::make_managed<Gtk::ScrolledWindow>();
    strip.set_policy(Gtk::PolicyType::AUTOMATIC, Gtk::PolicyType::NEVER);
    strip.set_child(quick_);
    notice.append(strip);
    discovery_.set_child(notice);
    append(discovery_);
    auto& form = box(9, Gtk::Orientation::VERTICAL);
    auto& selector = *Gtk::make_managed<Gtk::StackSwitcher>();
    selector.set_stack(stack_);
    form.append(selector);
    for (auto& family : session_.device_registry().families()) {
        auto id = std::string(family->family_id());
        if (auto plugin = registry_.find(id)) {
            auto widget = plugin->create_bind_form(session_, [this] { binding_.popdown(); });
            forms_.push_back(widget);
            stack_.add(*widget, id, std::string(family->display_name()));
        }
    }
    if (auto* initial = stack_.get_child_by_name("damiao"))
        stack_.set_visible_child(*initial);
    selector.set_visible(forms_.size() > 1);
    if (forms_.size() == 1)
        form.append(label(stack_.get_page(*forms_[0])->get_title(), "canopy-heading"));
    form.append(stack_);
    binding_.set_child(form);
    binding_.set_parent(add_);
    add_.signal_toggled().connect([this] {
        if (add_.get_active()) {
            binding_.popup();
        } else
            binding_.popdown();
    });
    binding_.signal_closed().connect([this] { add_.set_active(false); });
    all_.signal_clicked().connect([this] {
        // Ambiguous IDs require an explicit model choice. Re-read bound state
        // after each binding: families may match multiple candidate keys.
        for (auto& c : unbound_) {
            if (c.ambiguous)
                continue;
            auto discoveries = session_.snapshot().discoveries;
            auto it = std::ranges::find(discoveries, c.key, &DiscoveryCandidate::key);
            if (it != discoveries.end() && !it->bound)
                session_.bind_discovery(c);
        }
    });
    empty_.set_margin(40);
    empty_.add_css_class("canopy-muted");
    append(empty_);
    flow_.set_selection_mode(Gtk::SelectionMode::NONE);
    flow_.set_valign(Gtk::Align::START);
    flow_.set_margin(10);
    flow_.set_homogeneous(true);
    flow_.set_min_children_per_line(1);
    flow_.set_max_children_per_line(2);
    flow_.set_column_spacing(8);
    flow_.set_row_spacing(6);
    auto& scroll = *Gtk::make_managed<Gtk::ScrolledWindow>();
    scroll.set_vexpand(true);
    scroll.set_child(flow_);
    append(scroll);
}
DevicesView::~DevicesView() {
    binding_.unparent();
}
void DevicesView::prefill(const CanFrame& f) {
    std::vector<DiscoveryCandidate> candidates;
    session_.device_registry().probe_rx(f, candidates);
    for (auto& c : candidates) {
        auto* form = dynamic_cast<DeviceBindForm*>(stack_.get_child_by_name(c.family_id));
        if (form && form->prefill(f)) {
            stack_.set_visible_child(*form);
            add_.set_active(true);
            return;
        }
    }
    // With no passive match, keep the user's current family selection.
    if (auto* form = dynamic_cast<DeviceBindForm*>(stack_.get_visible_child()); form && form->prefill(f))
        add_.set_active(true);
}
void DevicesView::update(const SessionSnapshot& s) {
    auto next = s.discoveries | std::views::filter([&](const auto& c) { return s.connected && !c.bound; });
    if (!std::ranges::equal(next, unbound_, {}, &DiscoveryCandidate::key, &DiscoveryCandidate::key)) {
        unbound_.assign(next.begin(), next.end());
        while (auto* w = quick_.get_first_child())
            quick_.remove(*w);
        text(message_, std::format("被动发现 {} 个候选（未发送探测帧，绑定后默认失能）", unbound_.size()));
        for (auto& c : unbound_) {
            auto& b = *Gtk::make_managed<Gtk::Button>(c.label);
            b.signal_clicked().connect([this, c] { session_.bind_discovery(c); });
            quick_.append(b);
        }
        all_.set_sensitive(std::ranges::any_of(unbound_, [](auto& c) { return !c.ambiguous; }));
        discovery_.set_reveal_child(!unbound_.empty());
    }
    discovery_.set_sensitive(!upgrading(s));
    add_.set_sensitive(!upgrading(s));
    empty_.set_visible(s.devices.empty());
    estop_.set_sensitive(s.connected && s.channel_started);
    style(estop_, "canopy-estop-armed", std::ranges::any_of(s.devices, &DeviceInstanceSnapshot::enabled));
    std::erase_if(cards_, [&](auto& pair) {
        if (std::ranges::find(s.devices, pair.first, &DeviceInstanceSnapshot::instance_id) != s.devices.end())
            return false;
        flow_.remove(*pair.second->get_parent());
        return true;
    });
    for (auto& m : s.devices) {
        auto plugin = registry_.find(m.family_id);
        if (!plugin)
            continue;
        auto& card = cards_[m.instance_id];
        if (!card) {
            card = plugin->create_card(session_, m);
            flow_.append(*card);
        }
        card->update(s, m);
    }
}
} // namespace canopy::ui
