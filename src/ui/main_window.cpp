#include "canopy/ui/main_window.h"
#include "canopy/ui/bus_view.h"
#include "canopy/ui/devices_view.h"
#include "canopy/ui/diagnostics_panel.h"
#include "canopy/version.h"
#include "widgets.h"
#include <gtkmm/headerbar.h>
#include <gtkmm/icontheme.h>
#include <gtkmm/settings.h>
#include <gtkmm/stackswitcher.h>
#include <gtkmm/styleprovider.h>
#include <gtkmm/version.h>

namespace canopy::ui {
MainWindow::MainWindow(std::shared_ptr<CanopySession> session)
    : session_(session ? std::move(session) : std::make_shared<CanopySession>()),
      window_manager_(*this, *session_, default_device_ui_registry()), popover_(*session_) {
    set_title("Canopy");
    add_css_class("canopy");
    set_default_size(1240, 780);
    set_size_request(1040, 600);
    auto theme = Gtk::IconTheme::get_for_display(get_display());
    if (!theme->has_icon("canopy-bus-symbolic"))
        theme->add_resource_path("/org/wispcan/canopy/icons");
    css_->load_from_resource("/org/wispcan/canopy/style.css");
    Gtk::StyleProvider::add_provider_for_display(get_display(), css_,
                                                GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    auto settings = get_settings();
    auto changed = sigc::mem_fun(*this, &MainWindow::update_theme);
    settings->property_gtk_theme_name().signal_changed().connect(changed);
    settings->property_gtk_application_prefer_dark_theme().signal_changed().connect(changed);
#if GTKMM_CHECK_VERSION(4, 20, 0)
    settings->property_gtk_interface_color_scheme().signal_changed().connect(changed);
#endif
    update_theme();
    auto& bar = *Gtk::make_managed<Gtk::HeaderBar>();
    bar.add_css_class("canopy-bar");
    bar.add_css_class("canopy-surface");
    auto& adapter = box();
    adapter.append(icon("adapter"));
    summary_.set_max_width_chars(31);
    summary_.set_ellipsize(Pango::EllipsizeMode::END);
    adapter.append(summary_);
    wisp_.add_css_class("canopy-pill-wisp");
    adapter.append(wisp_);
    auto& arrow = *Gtk::make_managed<Gtk::Image>();
    arrow.set_from_icon_name("pan-down-symbolic");
    adapter.append(arrow);
    adapter_.set_child(adapter);
    adapter_.set_valign(Gtk::Align::CENTER);
    adapter_.add_css_class("canopy-adapter");
    bar.pack_start(adapter_);
    popover_.set_parent(adapter_);
    adapter_.signal_toggled().connect([this] {
        if (adapter_.get_active())
            popover_.open();
        else
            popover_.popdown();
    });
    popover_.signal_closed().connect([this] { adapter_.set_active(false); });

    devices_ = Gtk::make_managed<DevicesView>(*session_, modal_host_, window_manager_);
    bus_ = Gtk::make_managed<BusView>(*session_, [this](const CanFrame& f) {
        pages_.set_visible_child("devices");
        devices_->prefill(f);
    });
    pages_.add(*bus_, "bus", "总线");
    pages_.add(*devices_, "devices", "设备");
    auto& modes = *Gtk::make_managed<Gtk::StackSwitcher>();
    modes.set_stack(pages_);
    modes.set_valign(Gtk::Align::CENTER);
    modes.add_css_class("canopy-modes");
    bar.set_title_widget(modes);

    auto& health = box(5);
    health.append(icon("diag"));
    health.append(state_);
    health_.set_child(health);
    health_.set_valign(Gtk::Align::CENTER);
    health_.set_tooltip_text("诊断与 OTA");
    health_.add_css_class("canopy-health");
    bar.pack_end(health_);
    auto& stats = box(0, Gtk::Orientation::VERTICAL);
    stats.add_css_class("canopy-stats");
    stats.set_valign(Gtk::Align::CENTER);
    stats.append(load_);
    stats.append(rates_);
    load_.set_xalign(0);
    rates_.set_xalign(0);
    rates_.add_css_class("canopy-muted");
    stats.set_margin_start(10);
    stats.set_margin_end(8);
    stats.set_size_request(132, -1);
    spark_.set_valign(Gtk::Align::CENTER);
    bar.pack_end(stats);
    bar.pack_end(spark_);
    set_titlebar(bar);

    diag_ = Gtk::make_managed<DiagnosticsPanel>(*session_, [this] { health_.set_active(false); });
    drawer_.set_child(*diag_);
    drawer_.set_hexpand(false);
    drawer_.set_transition_type(Gtk::RevealerTransitionType::SLIDE_LEFT);
    drawer_.set_transition_duration(170);
    health_.signal_toggled().connect([this] {
        bus_->set_compact(health_.get_active());
        drawer_.set_reveal_child(health_.get_active());
    });
    auto& work = box(0);
    pages_.set_hexpand(true);
    work.append(pages_);
    work.append(drawer_);
    work.set_vexpand(true);
    auto& footer = box(18);
    footer.add_css_class("canopy-footer");
    footer.add_css_class("canopy-surface");
    footer.append(icon("bus", 15));
    expand(banner_);
    footer.append(banner_);
    footer.append(protocol_);
    footer.append(counts_);
    footer.append(label("Canopy " + std::string(version), "canopy-muted"));
    auto& body = box(0, Gtk::Orientation::VERTICAL);
    body.append(work);
    body.append(footer);
    modal_host_.set_content(body);
    modal_host_.attach_to_window(*this);
    modal_host_.open_changed.connect([this, &modes](bool open) {
        Gtk::Widget* controls[] = {&adapter_, &modes, &health_};
        for (auto* control : controls) {
            control->set_can_target(!open);
            control->set_can_focus(!open);
            style(*control, "canopy-bar-dimmed", open);
        }
        if (open)
            adapter_.set_active(false);
    });
    set_child(modal_host_);

    signal_close_request().connect(
        [this] {
            shutdown();
            return false;
        },
        false);
    dispatch_ = dispatcher_.connect([this] {
        // Wake from idle on publication; the frame timer coalesces bursts while active.
        if (!timer_.connected())
            refresh();
    });
    session_->set_notify_callback([this] { dispatcher_.emit(); });
    refresh();
}
void MainWindow::refresh() {
    auto s = session_->snapshot();
    if ((s.connected || upgrading(s)) && !timer_.connected())
        timer_ = Glib::signal_timeout().connect(
            [this] {
                refresh();
                return true;
            },
            33);
    else if (!s.connected && !upgrading(s))
        timer_.disconnect();
    auto name =
        s.adapter.kind == BackendKind::VirtualWispCanFd ? "Virtual WispCAN FD" : s.adapter.display_name;
    text(summary_, s.connected ? std::format("{} · {:g}M{}", name, s.config.nominal_bitrate / 1e6,
                                             s.config.fd ? " / FD" : "")
                               : "未连接 · 选择适配器");
    text(wisp_, s.is_wisp_native ? "WispNative" : "Wisp");
    wisp_.set_visible(s.has_wisp_ext);
    adapter_.set_sensitive(!upgrading(s));
    popover_.update(s);
    auto sample = s.connected ? s.sparkline.back() : BusSample{};
    spark_.update(s.sparkline);
    text(load_, std::format("负载  {:.1f} %", sample.load_percent));
    text(rates_, std::format("RX {:.0f}   TX {:.0f} fps", sample.rx_fps, sample.tx_fps));
    bool off = s.diag.can_state == uint8_t(CanBusState::BusOff);
    bool warn = s.diag.can_state || s.diag.rx_overruns || s.host_rx_drops || s.diag.sched_tx_err;
    text(state_, !s.connected ? "离线" : off ? "Bus-Off" : warn ? "告警" : "正常");
    pill(health_, !s.connected ? "idle" : off ? "err" : warn ? "warn" : "ok");
    text(banner_, s.banner.empty() ? "未连接" : s.banner);
    text(protocol_, !s.connected                               ? ""
                    : s.is_wisp_native                         ? "WispNative · 512B Bulk"
                    : s.has_wisp_ext                           ? "Wirelink EP0"
                    : s.adapter.kind == BackendKind::Slcan     ? "SLCAN"
                    : s.adapter.kind == BackendKind::SocketCan ? "SocketCAN"
                                                               : "gs_usb");
    text(counts_, std::format("{} 行  ·  时间流 {} 帧", s.rows.size(), s.trace_size));
    bus_->update(s);
    devices_->update(s);
    window_manager_.update(s);
    diag_->update(s);
}
void MainWindow::shutdown() {
    if (!dispatch_.connected())
        return;
    dispatch_.disconnect();
    timer_.disconnect();
    modal_host_.dismiss_immediate();
    window_manager_.close_all();
    // Join the publisher before releasing the dispatcher, including a gated OTA.
    session_->request_shutdown();
    session_->set_notify_callback({});
}
MainWindow::~MainWindow() {
    shutdown();
    popover_.unparent();
    Gtk::StyleProvider::remove_provider_for_display(get_display(), css_);
}
void MainWindow::update_theme() {
    auto settings = get_settings();
    const auto name = settings->property_gtk_theme_name().get_value().lowercase();
    bool dark = settings->property_gtk_application_prefer_dark_theme().get_value() ||
                name.find("dark") != Glib::ustring::npos;
#if GTKMM_CHECK_VERSION(4, 20, 0)
    const auto scheme = settings->property_gtk_interface_color_scheme().get_value();
    if (scheme == Gtk::InterfaceColorScheme::DARK)
        dark = true;
    if (scheme == Gtk::InterfaceColorScheme::LIGHT)
        dark = false;
#endif
    remove_css_class(dark ? "canopy-light" : "canopy-dark");
    add_css_class(dark ? "canopy-dark" : "canopy-light");
    window_manager_.set_dark_theme(dark);
}

} // namespace canopy::ui
