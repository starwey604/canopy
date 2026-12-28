#include "canopy/ui/device_detail_window.h"
#include "canopy/devices/lingkong.h"
#include "canopy/devices/robstride.h"
#include "canopy/ui/waveform_widget.h"
#include "widgets.h"

namespace canopy::ui {
namespace {
class DeviceSummary final : public DeviceDetailPanelBase {
    Gtk::Label status_;

  public:
    explicit DeviceSummary(const DeviceInstanceSnapshot& dev)
        : DeviceDetailPanelBase(Gtk::Orientation::VERTICAL, 10) {
        set_margin(14);
        set_valign(Gtk::Align::START);
        add_css_class("canopy-detail-section");
        auto& title = label(dev.name, "canopy-heading");
        expand(title);
        title.set_tooltip_text(dev.name);
        append(title);
        append(label(dev.model, "canopy-section"));
        auto& binding = label(dev.binding_summary, "canopy-mono");
        binding.set_selectable(true);
        binding.set_wrap(true);
        append(binding);
        status_.set_wrap(true);
        status_.set_xalign(0);
        status_.add_css_class("canopy-muted");
        append(status_);
    }
    void update(const SessionSnapshot& snap, const DeviceInstanceSnapshot& dev) override {
        text(status_, !snap.connected || !snap.channel_started ? "离线"
                      : dev.faulted                            ? "故障 · " + dev.fault_text
                      : dev.enabled                            ? "已使能"
                      : dev.disarmed_reason.empty()            ? "未使能"
                                                               : "未使能 · " + dev.disarmed_reason);
    }
};
} // namespace

DeviceDetailWindow::DeviceDetailWindow(CanopySession& session, const DeviceUiRegistry& registry,
                                       const DeviceInstanceSnapshot& dev)
    : session_(session), instance_id_(dev.instance_id) {
    set_name("device-detail-window");
    set_title(std::format("{} · {} — Canopy", dev.name, dev.model));
    set_default_size(1160, 700);
    set_size_request(860, 520);
    header_.add_css_class("canopy-bar");
    header_.add_css_class("canopy-surface");
    header_.set_title_widget(label(dev.model, "canopy-muted"));
    auto& identity = box(8);
    identity.set_margin_start(4);
    identity.append(icon("motor", 18));
    title_label_.set_text(dev.name);
    title_label_.set_max_width_chars(24);
    title_label_.set_ellipsize(Pango::EllipsizeMode::END);
    title_label_.add_css_class("canopy-heading");
    identity.append(title_label_);
    binding_label_.set_text(dev.binding_summary);
    binding_label_.add_css_class("canopy-mono");
    binding_label_.add_css_class("canopy-muted");
    identity.append(binding_label_);
    header_.pack_start(identity);
    estop_btn_.add_css_class("canopy-estop");
    estop_btn_.set_tooltip_text("失能所有绑定电机并停止周期发送");
    estop_btn_.signal_clicked().connect([this] { session_.trigger_estop(); });
    enable_btn_.signal_clicked().connect(
        [this] { session_.set_device_enabled(instance_id_, enable_btn_.get_active()); });
    auto& actions = box(8);
    actions.add_css_class("canopy-detail-actions");
    actions.set_valign(Gtk::Align::CENTER);
    actions.set_margin_end(8);
    state_pill_.add_css_class("canopy-detail-status");
    auto add_action = [&](Gtk::Widget& widget) {
        widget.set_valign(Gtk::Align::CENTER);
        action_height_->add_widget(widget);
        actions.append(widget);
    };
    add_action(state_pill_);
    add_action(enable_btn_);
    add_action(estop_btn_);
    header_.pack_end(actions);
    set_titlebar(header_);

    if (auto* plugin = registry.find(dev.family_id))
        detail_panel_ = plugin->create_detail_panel(session_, dev);
    if (!detail_panel_)
        detail_panel_ = Gtk::make_managed<DeviceSummary>(dev);
    left_scroll_.set_policy(Gtk::PolicyType::NEVER, Gtk::PolicyType::AUTOMATIC);
    left_scroll_.set_size_request(360, -1);
    left_scroll_.add_css_class("canopy-detail-sidebar");
    left_scroll_.set_child(*detail_panel_);
    waveform_ = Gtk::make_managed<WaveformWidget>(dev.telemetry);
    waveform_->set_hexpand(true);
    waveform_->set_vexpand(true);
    waveform_->set_size_request(480, -1);
    split_.set_start_child(left_scroll_);
    split_.set_end_child(*waveform_);
    split_.set_wide_handle(false);
    split_.set_resize_start_child(false);
    split_.set_resize_end_child(true);
    split_.set_shrink_start_child(false);
    split_.set_shrink_end_child(false);
    split_.set_position(396);
    set_child(split_);
}
DeviceDetailWindow::~DeviceDetailWindow() {
    prepare_close();
}
void DeviceDetailWindow::update(const SessionSnapshot& snap, const DeviceInstanceSnapshot& dev) {
    if (closing_)
        return;
    bool online = snap.connected && snap.channel_started;
    text(binding_label_, dev.binding_summary);
    text(state_pill_, !online ? "离线" : dev.faulted ? "故障" : dev.enabled ? "已使能" : "未使能");
    pill(state_pill_, !online ? "idle" : dev.faulted ? "err" : dev.enabled ? "ok" : "idle");
    enable_btn_.set_active(dev.enabled);
    auto action = dev.enabled ? "失能" : "使能";
    if (enable_btn_.get_label() != action)
        enable_btn_.set_label(action);
    style(enable_btn_, "canopy-primary", !dev.enabled);
    bool can_enable = can_send(snap) && !dev.faulted;
    if (dev.family_id == "damiao") {
        auto& m = *std::static_pointer_cast<const DamiaoState>(dev.state);
        can_enable &= !m.mode_uncertain && !m.param_op.active;
    }
    if (dev.family_id == "lingkong") {
        auto& m = *std::static_pointer_cast<const LingKongState>(dev.state);
        can_enable &= !m.calibrating && !m.rebooting && m.anchored && !m.pending &&
                      m.detected_protocol != LingKongProtocol::Auto;
    }
    if (dev.family_id == "robstride") {
        auto& m = *std::static_pointer_cast<const RobStrideState>(dev.state);
        can_enable &= m.synced && !m.pending;
    }
    enable_btn_.set_sensitive(online && (dev.enabled || can_enable));
    estop_btn_.set_sensitive(online);
    style(estop_btn_, "canopy-estop-armed",
          std::ranges::any_of(snap.devices, &DeviceInstanceSnapshot::enabled));
    left_scroll_.set_sensitive(online || (!snap.connected && detail_panel_->supports_offline_edits()));
    detail_panel_->update(snap, dev);
    // set_stream checks identity; keep the last capture when a disconnected driver drops its stream.
    if (snap.connected || dev.telemetry)
        waveform_->set_stream(dev.telemetry);
}
void DeviceDetailWindow::prepare_close() {
    if (closing_)
        return;
    closing_ = true;
    detail_panel_->on_window_closing();
    waveform_->on_window_closing();
}
} // namespace canopy::ui
