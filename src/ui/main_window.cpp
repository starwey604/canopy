#include "canopy/ui/main_window.h"
#include "canopy/ui/adapter_view.h"
#include "canopy/ui/bus_view.h"
#include "canopy/ui/devices_view.h"
#include "canopy/version.h"
#include "theme.h"
#include "widgets.h"
#include <giomm/menu.h>
#include <glibmm/main.h>
#include <gtkmm/eventcontrollerkey.h>
#include <gtkmm/gestureclick.h>
#include <gtkmm/grid.h>
#include <gtkmm/headerbar.h>
#include <gtkmm/icontheme.h>
#include <gtkmm/settings.h>
#include <gtkmm/shortcutcontroller.h>
#include <gtkmm/styleprovider.h>
#include <gtkmm/version.h>

namespace canopy::ui {
namespace {
const char* theme_key(ThemePreference t) {
    return t == ThemePreference::Light ? "light" : t == ThemePreference::Dark ? "dark" : "system";
}
std::string fps_text(double fps) {
    return fps >= 1000 ? std::format("{:.1f}k", fps / 1000) : std::format("{:.0f}", fps);
}
} // namespace

MainWindow::MainWindow(std::shared_ptr<CanopySession> session)
    : session_(session ? std::move(session) : std::make_shared<CanopySession>()),
      window_manager_(*this, *session_, default_device_ui_registry()), popover_(*session_, settings_) {
    set_title("Canopy");
    add_css_class("canopy");
    set_default_size(settings_.window_width() > 0 ? settings_.window_width() : 1240,
                     settings_.window_height() > 0 ? settings_.window_height() : 780);
    if (settings_.window_maximized())
        maximize();
    set_size_request(960, 600);
    auto icons = Gtk::IconTheme::get_for_display(get_display());
    if (!icons->has_icon("canopy-bus-symbolic"))
        icons->add_resource_path("/org/wispcan/canopy/icons");
    Gtk::Window::set_default_icon_name("org.wispcan.canopy");
    css_->load_from_resource("/org/wispcan/canopy/style.css");
    css_display_ = get_display();
    if (css_display_) {
        Gtk::StyleProvider::add_provider_for_display(css_display_, theme_css_,
                                                     GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
        Gtk::StyleProvider::add_provider_for_display(css_display_, css_,
                                                     GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    }
    auto gtk_settings = get_settings();
    auto changed = sigc::mem_fun(*this, &MainWindow::update_theme);
    gtk_settings->property_gtk_theme_name().signal_changed().connect(changed);
    gtk_settings->property_gtk_application_prefer_dark_theme().signal_changed().connect(changed);
#if GTKMM_CHECK_VERSION(4, 20, 0)
    gtk_settings->property_gtk_interface_color_scheme().signal_changed().connect(changed);
#endif
#ifdef _WIN32
    // GTK does not observe the Windows app theme; sample it while following the system.
    theme_poll_ = Glib::signal_timeout().connect_seconds(
        [this] {
            if (settings_.theme() == ThemePreference::System)
                update_theme();
            return true;
        },
        2);
#endif
    update_theme();

    devices_ = Gtk::make_managed<DevicesView>(*session_, modal_host_, window_manager_);
    bus_ = Gtk::make_managed<BusView>(*session_, settings_,
                                      BusViewHooks{.bind =
                                                       [this](const CanFrame& f) {
                                                           show_page("devices");
                                                           devices_->prefill(f);
                                                       },
                                                   .connect_to = [this](const std::string& id) { popover_.connect_to(id); },
                                                   .open_connect = [this] { open_connect(); },
                                                   .rescan = [this] { rescan(); }});
    adapter_view_ = Gtk::make_managed<AdapterView>(*session_, [this] { open_connect(); });
    pages_.add(*bus_, "bus", "总线");
    pages_.add(*devices_, "devices", "设备");
    pages_.add(*adapter_view_, "adapter", "适配器");
    pages_.property_visible_child().signal_changed().connect([this] { refresh(); });
    build_header();

    auto& footer = box(14);
    footer.add_css_class("canopy-footer");
    footer.add_css_class("canopy-surface");
    auto& health = box(6);
    health_dot_.add_css_class("canopy-dot");
    health.append(health_dot_);
    health_text_.set_name("footer-health-text");
    health.append(health_text_);
    health_.set_child(health);
    health_.set_name("footer-health");
    health_.add_css_class("canopy-footer-health");
    health_.set_tooltip_text("查看适配器与总线健康");
    health_.signal_clicked().connect([this] { show_page("adapter"); });
    footer.append(health_);
    expand(banner_);
    banner_.set_name("footer-banner");
    footer.append(banner_);
    protocol_.add_css_class("canopy-muted");
    footer.append(protocol_);
    counts_.add_css_class("canopy-muted");
    footer.append(counts_);
    footer.append(label("Canopy " + std::string(version), "canopy-muted"));

    auto& body = box(0, Gtk::Orientation::VERTICAL);
    pages_.set_vexpand(true);
    pages_.set_hexpand(true);
    body.append(pages_);
    body.append(footer);
    modal_host_.set_content(body);
    modal_host_.attach_to_window(*this);
    modal_host_.open_changed.connect([this](bool open) {
        // The header E-Stop deliberately stays live above any modal.
        Gtk::Widget* controls[] = {&adapter_, &modes_, &menu_};
        for (auto* control : controls) {
            control->set_can_target(!open);
            control->set_can_focus(!open);
            style(*control, "canopy-bar-dimmed", open);
        }
        if (open)
            adapter_.set_active(false);
    });
    set_child(modal_host_);
    install_actions();
    install_shortcuts();

    signal_close_request().connect(
        [this] {
            if (is_maximized())
                settings_.set_window_state(settings_.window_width(), settings_.window_height(), true);
            else
                settings_.set_window_state(get_width(), get_height(), false);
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
    rescan();
    refresh();
}

void MainWindow::build_header() {
    auto& bar = *Gtk::make_managed<Gtk::HeaderBar>();
    bar.add_css_class("canopy-bar");
    bar.add_css_class("canopy-surface");
    auto& chip = box(7);
    status_dot_.add_css_class("canopy-dot");
    chip.append(status_dot_);
    summary_.set_max_width_chars(34);
    summary_.set_ellipsize(Pango::EllipsizeMode::END);
    summary_.set_name("connect-summary");
    chip.append(summary_);
    auto& arrow = *Gtk::make_managed<Gtk::Image>();
    arrow.set_from_icon_name("pan-down-symbolic");
    chip.append(arrow);
    adapter_.set_child(chip);
    adapter_.set_valign(Gtk::Align::CENTER);
    adapter_.set_name("connect-button");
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
    auto dismiss = Gtk::GestureClick::create();
    dismiss->set_button(0);
    dismiss->set_propagation_phase(Gtk::PropagationPhase::CAPTURE);
    dismiss->signal_pressed().connect([this](int, double x, double y) {
        if (!popover_.get_visible())
            return;
        if (auto* hit = pick(x, y);
            hit && (hit == &adapter_ || hit->is_ancestor(adapter_) || hit == &popover_ || hit->is_ancestor(popover_)))
            return;
        popover_.popdown();
    });
    add_controller(dismiss);
    auto escape = Gtk::EventControllerKey::create();
    escape->signal_key_pressed().connect(
        [this](guint key, guint, Gdk::ModifierType) {
            if (key != GDK_KEY_Escape || !popover_.get_visible())
                return false;
            popover_.popdown();
            return true;
        },
        false);
    add_controller(escape);

    modes_.set_stack(pages_);
    modes_.set_valign(Gtk::Align::CENTER);
    modes_.add_css_class("canopy-modes");
    bar.set_title_widget(modes_);

    auto menu = Gio::Menu::create();
    auto appearance = Gio::Menu::create();
    appearance->append("跟随系统", "win.theme::system");
    appearance->append("浅色", "win.theme::light");
    appearance->append("深色", "win.theme::dark");
    menu->append_section("外观", appearance);
    auto languages = Gio::Menu::create();
    languages->append("简体中文", "win.language::zh_CN");
    auto language = Gio::Menu::create();
    language->append_submenu("语言", languages);
    menu->append_section(language);
    auto tools = Gio::Menu::create();
    tools->append("导出记录…", "win.export");
    tools->append("键盘快捷键", "win.shortcuts");
    tools->append("关于 Canopy", "win.about");
    menu->append_section(tools);
    menu_.set_menu_model(menu);
    menu_.set_icon_name("canopy-menu-symbolic");
    menu_.set_tooltip_text("主菜单");
    menu_.set_name("main-menu");
    menu_.set_valign(Gtk::Align::CENTER);
    menu_.add_css_class("canopy-menu");
    bar.pack_end(menu_);

    stats_.add_css_class("canopy-stats");
    stats_.set_name("header-stats");
    spark_.set_valign(Gtk::Align::CENTER);
    stats_box_.append(spark_);
    stats_box_.append(stats_);
    stats_box_.set_valign(Gtk::Align::CENTER);
    stats_box_.set_margin_end(6);
    bar.pack_end(stats_box_);

    auto& stop = box(6);
    stop.append(icon("estop"));
    stop.append(label("急停"));
    estop_.set_child(stop);
    estop_.set_name("header-estop");
    estop_.add_css_class("canopy-estop");
    estop_.add_css_class("canopy-estop-armed");
    estop_.set_valign(Gtk::Align::CENTER);
    estop_.set_tooltip_text("失能全部电机并停止周期发送");
    estop_.set_visible(false);
    estop_.set_margin_start(6);
    estop_.signal_clicked().connect([this] {
        session_->trigger_estop();
        refresh();
    });
    // Next to the connection chip so its appearance never shifts the centered page switcher.
    bar.pack_start(estop_);
    set_titlebar(bar);
}

void MainWindow::install_actions() {
    theme_action_ = add_action_radio_string(
        "theme",
        [this](const Glib::ustring& value) {
            set_theme_preference(value == "light"  ? ThemePreference::Light
                                 : value == "dark" ? ThemePreference::Dark
                                                   : ThemePreference::System);
        },
        theme_key(settings_.theme()));
    // Placeholder until translations ship; the action already persists the choice.
    add_action_radio_string(
        "language",
        [this](const Glib::ustring& value) {
            settings_.set_language(value);
            if (auto action = std::dynamic_pointer_cast<Gio::SimpleAction>(lookup_action("language")))
                action->change_state(value);
        },
        "zh_CN");
    add_action("export", [this] { bus_->export_trace(); });
    add_action("shortcuts", [this] { show_shortcuts(); });
    add_action("about", [this] { show_about(); });
}

void MainWindow::install_shortcuts() {
    auto controller = Gtk::ShortcutController::create();
    auto add = [&](const char* trigger, std::function<bool()> run) {
        auto action = Gtk::CallbackAction::create([this, run](Gtk::Widget&, const Glib::VariantBase&) {
            return !modal_host_.is_open() && run();
        });
        controller->add_shortcut(Gtk::Shortcut::create(Gtk::ShortcutTrigger::parse_string(trigger), action));
    };
    auto page = [this](const char* name) {
        return [this, name] {
            show_page(name);
            return true;
        };
    };
    add("<Control>1", page("bus"));
    add("<Control>2", page("devices"));
    add("<Control>3", page("adapter"));
    add("<Control>f", [this] {
        show_page("bus");
        bus_->focus_search();
        return true;
    });
    auto on_bus = [this](void (BusView::*method)()) {
        return [this, method] {
            if (pages_.get_visible_child_name() != "bus")
                return false;
            (bus_->*method)();
            return true;
        };
    };
    add("space", on_bus(&BusView::toggle_pause));
    add("<Control>l", on_bus(&BusView::clear));
    add("<Control>i", on_bus(&BusView::toggle_detail));
    add("<Control>s", [this] {
        bus_->export_trace();
        return true;
    });
    add("<Control>question", [this] {
        show_shortcuts();
        return true;
    });
    add("F1", [this] {
        show_shortcuts();
        return true;
    });
    add_controller(controller);
}

void MainWindow::show_page(const char* name) {
    if (popover_.get_visible())
        popover_.popdown();
    pages_.set_visible_child(name);
}

void MainWindow::set_theme_preference(ThemePreference pref) {
    settings_.set_theme(pref);
    if (theme_action_)
        theme_action_->change_state(Glib::ustring(theme_key(pref)));
    update_theme();
}

void MainWindow::open_connect() {
    if (modal_host_.is_open() || !adapter_.get_sensitive())
        return;
    adapter_.set_active(true);
}

void MainWindow::rescan() {
    auto s = session_->snapshot();
    if (s.connected || upgrading(s) || !bus_)
        return;
    popover_.enumerate();
    bus_->set_adapters(popover_.adapters(), settings_.last_connection());
}

void MainWindow::show_shortcuts() {
    auto& page = box(10, Gtk::Orientation::VERTICAL);
    page.set_name("shortcuts-page");
    auto& grid = *Gtk::make_managed<Gtk::Grid>();
    grid.set_row_spacing(8);
    grid.set_column_spacing(24);
    int row = 0;
    auto section = [&](const char* title) {
        auto& l = label(title, "canopy-section");
        if (row)
            l.set_margin_top(8);
        grid.attach(l, 0, row++, 2);
    };
    auto item = [&](const char* keys, const char* what) {
        auto& k = label(keys, "canopy-kbd");
        k.set_halign(Gtk::Align::START);
        grid.attach(k, 0, row);
        grid.attach(label(what), 1, row++);
    };
    section("通用");
    item("Ctrl + 1 / 2 / 3", "切换到总线、设备、适配器");
    item("Ctrl + S", "导出记录");
    item("F1", "显示键盘快捷键");
    section("总线");
    item("Ctrl + F", "过滤帧");
    item("空格", "暂停或继续显示");
    item("Ctrl + L", "清空记录");
    item("Ctrl + I", "显示或隐藏帧详情");
    section("发送");
    item("Enter", "在数据框中发送当前帧");
    page.append(grid);
    modal_host_.open(page, {.title = "键盘快捷键", .width = 420, .max_height = 520});
}

void MainWindow::show_about() {
    auto& page = box(14, Gtk::Orientation::VERTICAL);
    page.set_name("about-page");
    auto& hero = box(14);
    auto& logo = *Gtk::make_managed<Gtk::Image>();
    logo.set_from_icon_name("org.wispcan.canopy");
    logo.set_pixel_size(56);
    hero.append(logo);
    auto& title = box(2, Gtk::Orientation::VERTICAL);
    title.append(label("Canopy", "canopy-display"));
    title.append(label("版本 " + std::string(version), "canopy-muted"));
    hero.append(title);
    page.append(hero);
    auto& about = label("面向 WispCAN 与通用 CAN 适配器的跨平台总线调试工作台。");
    about.set_wrap(true);
    page.append(about);
    page.append(label(std::format("GTK {}.{}.{} · gtkmm {}.{}.{}", gtk_get_major_version(), gtk_get_minor_version(),
                                  gtk_get_micro_version(), GTKMM_MAJOR_VERSION, GTKMM_MINOR_VERSION,
                                  GTKMM_MICRO_VERSION),
                      "canopy-muted"));
    auto& heading = label("第三方组件", "canopy-section");
    heading.set_margin_top(4);
    page.append(heading);
    auto& grid = *Gtk::make_managed<Gtk::Grid>();
    grid.set_row_spacing(6);
    grid.set_column_spacing(24);
    const std::pair<const char*, const char*> parts[] = {
        {"GTK 4 / gtkmm 4", "LGPL-2.1-or-later"}, {"libusb", "LGPL-2.1-or-later"},
        {"nlohmann/json", "MIT"},                 {"Astrial", "ISC"},
        {"Wirelink 协议文件", "ISC"},             {"wispcan-sdk", "Apache-2.0"},
        {"OnePID", "BSD"}};
    int row = 0;
    for (auto [name, license] : parts) {
        grid.attach(label(name), 0, row);
        grid.attach(label(license, "canopy-muted"), 1, row++);
    }
    page.append(grid);
    modal_host_.open(page, {.title = "关于 Canopy", .width = 440, .max_height = 560});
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
    if (was_connected_ != s.connected) {
        was_connected_ = s.connected;
        if (!s.connected)
            rescan();
    }
    if (!s.connected && !upgrading(s)) {
        if (!scan_timer_.connected())
            scan_timer_ = Glib::signal_timeout().connect_seconds(
                [this] {
                    if (!popover_.get_visible())
                        rescan();
                    return true;
                },
                3);
    } else
        scan_timer_.disconnect();

    auto name =
        s.adapter.kind == BackendKind::VirtualWispCanFd ? "Virtual WispCAN FD" : s.adapter.display_name;
    auto& c = s.config;
    text(summary_, s.connected ? std::format("{} · {}{}", name, rate_text(c.nominal_bitrate),
                                             c.fd ? " / " + rate_text(c.data_bitrate) + " FD" : "")
                               : "连接适配器");
    auto health = health_state(s);
    status_dot_.set_visible(s.connected);
    dot(status_dot_, health);
    style(adapter_, "canopy-connect-cta", !s.connected);
    adapter_.set_tooltip_text(s.connected ? "适配器与总线设置" : "选择并连接 CAN 适配器");
    adapter_.set_sensitive(!upgrading(s));
    popover_.update(s);

    auto sample = s.connected ? s.sparkline.back() : BusSample{};
    spark_.update(s.sparkline);
    stats_box_.set_visible(s.connected);
    text(stats_, std::format("{:.1f}%  ·  {} fps", sample.load_percent, fps_text(sample.rx_fps + sample.tx_fps)));
    stats_box_.set_tooltip_text(std::format("总线负载 {:.1f}%（估算，最近 60 秒）\nRX {:.0f} fps · TX {:.0f} fps",
                                            sample.load_percent, sample.rx_fps, sample.tx_fps));

    bool enabled = std::ranges::any_of(s.devices, &DeviceInstanceSnapshot::enabled);
    estop_.set_visible(s.connected && enabled && pages_.get_visible_child_name() != "devices");

    health_.set_visible(s.connected);
    dot(health_dot_, health);
    std::string state = health == std::string_view("err")    ? "Bus-Off"
                        : s.diag.can_state                    ? can_state_text(s.diag.can_state)
                        : health == std::string_view("warn") ? "有告警"
                                                              : "总线正常";
    text(health_text_, std::format("{} · TEC {} / REC {}", state, s.diag.tx_err_cnt, s.diag.rx_err_cnt));
    text(banner_, s.banner.empty() ? (s.connected ? "" : "未连接") : s.banner);
    text(protocol_, !s.connected                               ? ""
                    : s.is_wisp_native                         ? "WispNative · 512 B Bulk"
                    : s.has_wisp_ext                           ? "gs_usb + Wirelink"
                    : s.adapter.kind == BackendKind::Slcan     ? "SLCAN"
                    : s.adapter.kind == BackendKind::SocketCan ? "SocketCAN"
                                                               : "gs_usb");
    text(counts_, std::format("{} 个 ID · {} 帧", s.rows.size(), s.trace_size));
    if (auto action = std::dynamic_pointer_cast<Gio::SimpleAction>(lookup_action("export")))
        action->set_enabled(s.trace_size > 0);
    bus_->update(s);
    devices_->update(s);
    adapter_view_->update(s);
    window_manager_.update(s);
}

void MainWindow::shutdown() {
    if (!dispatch_.connected())
        return;
    dispatch_.disconnect();
    timer_.disconnect();
    scan_timer_.disconnect();
    theme_poll_.disconnect();
    modal_host_.dismiss_immediate();
    window_manager_.close_all();
    // Join the publisher before releasing the dispatcher, including a gated OTA.
    session_->request_shutdown();
    session_->set_notify_callback({});
}

MainWindow::~MainWindow() {
    shutdown();
    popover_.unparent();
    if (css_display_) {
        Gtk::StyleProvider::remove_provider_for_display(css_display_, css_);
        Gtk::StyleProvider::remove_provider_for_display(css_display_, theme_css_);
        css_display_.reset();
    }
}

void MainWindow::update_theme() {
    auto pref = settings_.theme();
    bool dark = pref == ThemePreference::Dark || (pref == ThemePreference::System && system_prefers_dark(get_settings()));
    if (dark == dark_ && has_css_class(dark ? "canopy-dark" : "canopy-light"))
        return;
    dark_ = dark;
    theme_css_->load_from_resource(dark ? "/org/wispcan/canopy/theme-dark.css" : "/org/wispcan/canopy/theme-light.css");
    remove_css_class(dark ? "canopy-light" : "canopy-dark");
    add_css_class(dark ? "canopy-dark" : "canopy-light");
    window_manager_.set_dark_theme(dark);
}

} // namespace canopy::ui
