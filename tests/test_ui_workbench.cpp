#include "canopy/ui/main_window.h"
#include "canopy/ui/adapter_view.h"
#include "canopy/ui/app_settings.h"
#include "canopy/ui/bus_view.h"
#include "canopy/ui/devices_view.h"
#include "canopy/ui/dual_track_slider.h"
#include "gtk_test_helpers.h"
#include "canopy/devices/dji_rm.h"
#include <gtkmm/dropdown.h>
#include <gtkmm/entry.h>
#include <gtkmm/headerbar.h>
#include <gtkmm/image.h>
#include <gtkmm/menubutton.h>
#include <gtkmm/progressbar.h>
#include <gtkmm/settings.h>
#include <gtkmm/stackswitcher.h>
#include <gtkmm/application.h>
#include <gtkmm/version.h>
#include <string_view>

using namespace canopy;
using namespace canopy::ui;
using namespace gtk_test;
namespace {
void theme(MainWindow& w, bool dark) {
    auto settings = w.get_settings();
#if GTKMM_CHECK_VERSION(4, 20, 0)
    settings->property_gtk_interface_color_scheme() =
        dark ? Gtk::InterfaceColorScheme::DARK : Gtk::InterfaceColorScheme::LIGHT;
#else
    settings->property_gtk_theme_name() = "Default";
    settings->property_gtk_application_prefer_dark_theme() = dark;
#endif
    CHECK(w.has_css_class(dark ? "canopy-dark" : "canopy-light"));
}
// GTK 4.24 Broadway submits the same frame twice for a popover and its parent.
// Exercise mapped popovers synchronously there and retire their native surfaces
// before the next frame. Other backends also wait for the popup paint.
bool shared_popup_clock(Gtk::Popover& popup) {
    return gtk_get_minor_version() >= 24 &&
           G_OBJECT_TYPE_NAME(popup.get_display()->gobj()) == std::string_view("GdkBroadwayDisplay");
}
void popup_ready(Gtk::Popover& popup) {
    wait([&] { return popup.get_mapped(); });
    if (!shared_popup_clock(popup))
        gtk_test_widget_wait_for_draw(GTK_WIDGET(popup.gobj()));
}
void popup_closed(Gtk::Popover& popup) {
    wait([&] { return !popup.get_mapped(); });
    if (shared_popup_clock(popup))
        gtk_widget_unrealize(GTK_WIDGET(popup.gobj()));
}
void menu_action(Gtk::ColumnView& view, const char* name) {
    Gtk::Label* cell = nullptr;
    wait([&] {
        cell = find<Gtk::Label>(
            view, [](auto& l) { return l.get_mapped() && l.get_width() > 0 && l.get_text() == "0x011"; });
        return cell;
    });
    CHECK(cell);
    right_click(view, *cell);
    auto& menu = widget<Gtk::PopoverMenu>(view);
    popup_ready(menu);
    CHECK(view.activate_action(name));
    menu.popdown();
    popup_closed(menu);
}
bool has(const std::string& text, std::string_view part) {
    return text.find(part) != std::string::npos;
}
} // namespace
int main() try {
    if (!gtk_init_check())
        return 77;
    isolate_settings();
    auto app =
        Gtk::Application::create("org.wispcan.canopy.workbench", Gio::Application::Flags::NON_UNIQUE);
    CHECK(app->register_application());
    auto usb = std::make_shared<VirtualUsbTransport>();
    auto demo = usb->device();
    auto session = std::make_shared<CanopySession>(usb);
    auto snap = [&] { return session->snapshot(); };
    MainWindow window(session);
    app->add_window(window);
    window.set_size_request(1200, 760);
    window.set_default_size(1200, 760);
    window.get_settings()->property_gtk_enable_animations() = false;
    theme(window, false);
    window.present();
    settle();

    auto& header = *window.get_titlebar();
    auto& adapter = widget<AdapterPopover>(window);
    auto& connect_button = widget<Gtk::ToggleButton>(header, "connect-button");
    CHECK(adapter.get_parent() == &connect_button);
    CHECK(label_text(header, "connect-summary") == "连接适配器");
    CHECK(connect_button.has_css_class("canopy-connect-cta"));
    auto& header_estop = widget<Gtk::Button>(header, "header-estop");
    CHECK(!header_estop.get_visible() && header_estop.has_css_class("canopy-estop"));
    CHECK(!widget<Gtk::Label>(header, "header-stats").get_mapped());
    auto& devices = widget<DevicesView>(window);
    auto& stop = widget<Gtk::Button>(devices, "devices-estop");
    auto& modes = widget<Gtk::StackSwitcher>(header);
    auto& bus = widget<BusView>(window);
    auto& page = widget<AdapterView>(window);
    auto& health = widget<Gtk::Button>(window, "footer-health");
    auto& view = widget<Gtk::ColumnView>(bus);
    auto model = std::dynamic_pointer_cast<Gtk::SingleSelection>(view.get_model());
    CHECK(model);
    CHECK(!stop.is_sensitive() && !snap().connected && !health.get_visible());

    // Appearance follows the system by default; an explicit choice persists.
    CHECK(window.settings().theme() == ThemePreference::System);
    CHECK(window.activate_action("win.theme", Glib::Variant<Glib::ustring>::create("dark")));
    CHECK(window.has_css_class("canopy-dark") && AppSettings().theme() == ThemePreference::Dark);
    CHECK(window.activate_action("win.theme", Glib::Variant<Glib::ustring>::create("system")));
    CHECK(window.has_css_class("canopy-light") && AppSettings().theme() == ThemePreference::System);
    CHECK(window.activate_action("win.language", Glib::Variant<Glib::ustring>::create("zh_CN")));

    // Offline onboarding lists the detected adapters with one-click connect.
    CHECK(widget<Gtk::Box>(bus, "bus-onboarding").get_mapped());
    screenshot(window, "bus_offline_light.png");

    // Dark-mode offline popover keeps light ink (no CTA leak) and avoids nested autohide grabs.
    CHECK(!adapter.get_autohide());
    theme(window, true);
    click(connect_button);
    popup_ready(adapter);
    auto* heading = find<Gtk::Label>(adapter, [](auto& l) { return l.get_text() == "连接适配器"; });
    CHECK(heading);
    GdkRGBA ink{};
    gtk_widget_get_color(GTK_WIDGET(heading->gobj()), &ink);
    CHECK(ink.red > 0.7f && ink.green > 0.7f && ink.blue > 0.7f);
    {
        auto press_window = [&](Gtk::Widget& target) {
            graphene_rect_t rect{};
            CHECK(gtk_widget_compute_bounds(target.gobj(), GTK_WIDGET(window.gobj()), &rect));
            auto* list = gtk_widget_observe_controllers(GTK_WIDGET(window.gobj()));
            for (unsigned i = 0; i < g_list_model_get_n_items(list); ++i) {
                auto* c = g_list_model_get_item(list, i);
                if (GTK_IS_GESTURE_CLICK(c) && gtk_gesture_single_get_button(GTK_GESTURE_SINGLE(c)) == 0)
                    g_signal_emit_by_name(c, "pressed", 1, rect.origin.x + rect.size.width / 2.,
                                          rect.origin.y + rect.size.height / 2.);
                g_object_unref(c);
            }
            g_object_unref(list);
        };
        press_window(connect_button);
        settle(30ms);
        CHECK(adapter.get_visible());
        press_window(modes);
        popup_closed(adapter);
        CHECK(!connect_button.get_active());
    }
    theme(window, false);
    press(bus, "quick-connect-0");
    wait([&] { return snap().connected && stop.is_sensitive(); });
    CHECK(AppSettings().last_connection() && AppSettings().last_connection()->adapter_id == snap().adapter.id);
    wait([&] { return contains(view, "0x011") && model->get_n_items() == 6; });
    CHECK(snap().has_wisp_ext && snap().config.fd && demo->bus_tx_count() == 0);
    CHECK(has(label_text(header, "connect-summary"), "Virtual WispCAN FD"));
    CHECK(!connect_button.has_css_class("canopy-connect-cta"));
    wait([&] { return health.get_mapped() && has(label_text(window, "footer-health-text"), "总线正常"); });
    CHECK(widget<Gtk::Label>(header, "header-stats").get_mapped());
    auto first = model->get_object(0);
    settle();
    CHECK(model->get_object(0) == first);
    press(bus, "bus-stream");
    wait([&] { return model->get_n_items() > 6 && contains(view, "#"); });
    press(bus, "bus-pause");
    auto frozen = model->get_n_items();
    wait([&] { return snap().trace_size > frozen + 5 && has(label_text(bus, "bus-cached"), "帧待显示"); });
    CHECK(model->get_n_items() == frozen);
    press(bus, "bus-pause");
    wait([&] { return model->get_n_items() > frozen; });
    press(bus, "bus-aggregate");
    auto& search = widget<Gtk::SearchEntry>(bus, "bus-search");
    search.set_text("0x011");
    wait([&] { return model->get_n_items() == 1; });
    search.set_text("周期 #");
    wait([&] { return model->get_n_items() == 0; });
    search.set_text("");
    wait([&] { return model->get_n_items() == 6; });
    press(bus, "bus-detail");
    wait([&] { return contains(bus, "达妙 MIT") && contains(bus, "B0"); });
    press(bus, "bus-detail");
    settle();
    CHECK(demo->bus_tx_count() == 0);

    // Single-shot editor, recent history and favorites.
    click(widget<Gtk::ToggleButton>(bus, "tx-disclosure"));
    settle();
    menu_action(view, "frame.send");
    settle();
    auto& editor = widget<Gtk::Box>(bus, "single-editor");
    CHECK(widget<Gtk::Entry>(editor, "frame-id").get_text() == "0x011");
    auto& data = widget<Gtk::Entry>(editor, "frame-data");
    CHECK(data.get_text().size() == 23);
    data.set_text("0Z");
    CHECK(!widget<Gtk::Button>(editor, "frame-submit").is_sensitive());
    widget<Gtk::DropDown>(editor, "frame-type").set_selected(2);
    data.set_text("00 01 02 03 04 05 06 07 08 09 0A 0B 0C 0D 0E 0F");
    press(editor, "frame-submit");
    wait([&] { return contains(view, "TX") && contains(view, "FD BRS"); });
    CHECK(AppSettings().recent().size() == 1 && AppSettings().recent()[0].dlc == 16);
    auto& star = widget<Gtk::MenuButton>(bus, "favorite-add");
    star.popup();
    popup_ready(*star.get_popover());
    widget<Gtk::Entry>(*star.get_popover(), "favorite-name").set_text("FD 测试");
    press(*star.get_popover(), "favorite-save");
    popup_closed(*star.get_popover());
    auto& chip = widget<Gtk::Box>(bus, "favorite-0");
    CHECK(contains(chip, "FD 测试") && AppSettings().favorites().size() == 1);
    data.set_text("00");
    click(*dynamic_cast<Gtk::Button*>(chip.get_first_child()));
    CHECK(data.get_text().size() == 47);
    screenshot(window, "bus_single_light.png");

    // Periodic slots: SET stores, the row's toggle starts.
    menu_action(view, "frame.schedule");
    settle();
    CHECK(label_text(bus, "slot-engine") == "设备端定时");
    auto& scheduler = widget<Gtk::Box>(bus, "slot-editor");
    CHECK(widget<Gtk::Entry>(scheduler, "frame-id").get_text() == "0x011");
    widget<Gtk::Entry>(scheduler, "frame-id").set_text("0x301");
    press(scheduler, "frame-submit");
    auto& slot = widget<Gtk::Box>(bus, "slot-0");
    wait([&] { return slot.get_mapped() && label_text(slot, "slot-0-status") == "已停止"; });
    CHECK(!snap().slots[0].active);
    press(slot, "slot-0-toggle");
    // Reveal the new row: the open scheduler can leave it outside the virtualized viewport.
    click(widget<Gtk::ToggleButton>(bus, "tx-disclosure"));
    wait([&] { return contains(view, "周期 #0") && snap().slots[0].tx_ok > 0; });
    click(widget<Gtk::ToggleButton>(bus, "tx-disclosure"));
    gtk_test_widget_wait_for_draw(GTK_WIDGET(view.gobj()));
    CHECK(has(label_text(bus, "slot-usage"), "1 / 1 运行中"));
    CHECK(!stop.get_mapped() && !stop.has_css_class("canopy-estop-armed"));
    wait([&] { return snap().sparkline.back().rx_fps > 0; });
    screenshot(window, "bus_light.png");
    theme(window, true);
    screenshot(window, "bus_dark.png");

    menu_action(view, "frame.bind");
    auto& form = widget<ModalDialogHost>(window);
    wait([&] { return form.is_open(); });
    CHECK(form.depth() == 1 && dynamic_cast<DeviceBindForm*>(form.current_content()));
    CHECK(widget<Gtk::Entry>(form, "motor-tx").get_text() == "0x01");
    CHECK(widget<Gtk::Entry>(form, "motor-rx").get_text() == "0x11");
    CHECK(snap().motors.empty());
    form.dismiss();
    wait([&] { return !form.is_open(); });
    wait([&] { return has(label_text(devices, "discovery-message"), "发现 7 个设备"); });
    click(devices, "绑定 达妙 #1 (0x01/0x11)");
    wait([&] {
        return contains(devices, "未使能") && contains(devices, "FW 7018.03") &&
               button(devices, "使能").is_sensitive();
    });
    CHECK(contains(stop, "急停") && !stop.has_css_class("canopy-estop-armed"));
    CHECK(widget<Gtk::Image>(stop).get_icon_name() == "canopy-estop-symbolic");
    CHECK(snap().motors.size() == 1 && !snap().motors[0].enabled);
    auto& scale = widget<Gtk::Scale>(widget<DualTrackSlider>(devices));
    CHECK(!scale.is_sensitive());
    click(devices, "使能");
    wait([&] { return scale.is_sensitive() && snap().motors[0].enabled; });
    gtk_test_widget_wait_for_draw(GTK_WIDGET(window.gobj()));
    CHECK(scale.get_width() > 100);
    auto* target = scale.get_parent()->pick(scale.get_width() / 2., scale.get_height() / 2.);
    CHECK(target && (target == &scale || target->is_ancestor(scale)));
    scale.set_value(30.);
    CHECK(snap().motors[0].target.p_des == 12.5);
    scale.set_value(2.0);
    CHECK(snap().motors[0].target.p_des == 2.);
    scale.set_value(.65);
    wait([&] {
        auto motor = snap().motors[0];
        return motor.telemetry && motor.telemetry->pos > .25 && motor.target.kp == 10;
    });
    press(devices, "discovery-add-all");
    wait([&] {
        return snap().motors.size() == 3 &&
               find<DeviceCardBase>(devices, [](auto& c) { return contains(c, "达妙 #3"); }) &&
               find<DeviceCardBase>(devices, [](auto& c) { return contains(c, "M3508"); });
    });
    CHECK(snap().motors[0].enabled && stop.has_css_class("canopy-estop-armed"));
    CHECK(!find<Gtk::Label>(devices, [](auto& l) {
        return l.get_mapped() && l.has_css_class("canopy-banner-warn");
    }));
    CHECK(!snap().motors[1].enabled && !snap().motors[2].enabled);
    auto* dji = find<DeviceCardBase>(devices, [](auto& card) { return contains(card, "M3508"); });
    CHECK(dji && snap().devices.size() == 5);
    click(*dji, "速度");
    click(*dji, "使能");
    wait([&] {
        for (auto& dev : snap().devices)
            if (dev.model == "C620/M3508")
                return dev.enabled &&
                       std::static_pointer_cast<const DjiState>(dev.state)->mode == DjiControlMode::Velocity;
        return false;
    });
    screenshot(window, "devices_dark.png");
    // The header E-Stop appears on other pages while any motor is enabled.
    CHECK(!header_estop.get_visible());
    window.show_page("bus");
    wait([&] { return header_estop.get_mapped(); });
    screenshot(window, "bus_estop_dark.png");
    click(header_estop);
    CHECK(snap().estop_count == 1 && std::ranges::none_of(snap().devices, &DeviceInstanceSnapshot::enabled));
    wait([&] { return !header_estop.get_visible(); });
    window.show_page("devices");
    wait([&] { return contains(devices, "急停已失能") && !stop.has_css_class("canopy-estop-armed"); });
    CHECK(!snap().motors[0].enabled && !snap().slots[0].active && !scale.is_sensitive());
    theme(window, false);

    // Adapter page, reached from the footer health indicator.
    press(window, "footer-health");
    wait([&] { return page.get_mapped() && label_text(page, "health-iso") == "已供电"; });
    auto& alias = widget<Gtk::Entry>(page, "adapter-alias");
    alias.set_text("Bench A");
    press(page, "adapter-alias-save");
    CHECK(snap().device_alias == "Bench A");
    press(page, "adapter-identify");
    CHECK(!widget<Gtk::Button>(page, "fw-mode-switch").get_mapped());
    press(page, "fault-overrun");
    wait([&] { return snap().diag.rx_overruns >= 5 && has(label_text(window, "footer-health-text"), "有告警"); });
    press(page, "fault-bus-off");
    wait([&] { return has(label_text(window, "footer-health-text"), "Bus-Off"); });
    press(page, "fault-bus-off");
    wait([&] { return !has(label_text(window, "footer-health-text"), "Bus-Off"); });
    window.show_page("devices");
    click(devices, "使能");
    wait([&] { return snap().motors[0].enabled && stop.has_css_class("canopy-estop-armed"); });
    window.show_page("adapter");
    wait([&] { return header_estop.get_mapped(); });
    press(page, "fault-reconnect");
    window.show_page("devices");
    wait([&] { return contains(devices, "重连已自动失能") && snap().connected; });
    CHECK(!snap().motors[0].enabled && !snap().slots[0].active);
    window.show_page("adapter");
    wait([&] { return page.get_mapped(); });
    press(page, "fw-generate");
    CHECK(has(label_text(page, "fw-image"), "CRC-32"));
    auto old = snap().ota_info.slot0_ver;
    auto& gate = demo->gate();
    gate.arm("ota_write_seq:64");
    press(page, "fw-start");
    CHECK(gate.wait_until_hit("ota_write_seq:64", 2s));
    auto& progress = widget<Gtk::ProgressBar>(page, "fw-progress");
    wait([&] {
        return has(label_text(page, "fw-phase"), "正在上传") && progress.get_fraction() > 0 &&
               progress.get_fraction() < 1;
    });
    CHECK(!snap().channel_started && snap().ota_written == 64 * 192 &&
          widget<Gtk::Button>(page, "fw-abort").is_sensitive());
    screenshot(window, "adapter_ota_light.png");
    gate.release("ota_write_seq:64");
    wait([&] { return snap().ota_phase == OtaPhase::Verified && widget<Gtk::Box>(page, "fw-trial").get_mapped(); });
    CHECK(!snap().ota_info.img_confirmed && snap().ota_info.slot0_ver.revision == old.revision + 1);
    screenshot(window, "adapter_trial_light.png");
    press(page, "fw-confirm");
    wait([&] { return snap().ota_info.img_confirmed && has(label_text(page, "fw-phase"), "更新完成"); });
    CHECK(!widget<Gtk::Box>(page, "fw-trial").get_visible());
    press(page, "fw-generate");
    gate.arm("ota_write_seq:3");
    press(page, "fw-start");
    CHECK(gate.wait_until_hit("ota_write_seq:3", 2s));
    wait([&] { return widget<Gtk::Button>(page, "fw-abort").is_sensitive(); });
    press(page, "fw-abort");
    wait([&] { return has(label_text(page, "fw-phase"), "已中止") && snap().ota_phase == OtaPhase::Aborted; });

    // Disconnect and reconnect through the popover to the generic adapter.
    click(connect_button);
    popup_ready(adapter);
    press(adapter, "adapter-connect");
    popup_closed(adapter);
    wait([&] { return !stop.is_sensitive() && widget<Gtk::Box>(page, "adapter-empty").get_mapped(); });
    click(connect_button);
    popup_ready(adapter);
    auto& dropdown = widget<Gtk::DropDown>(adapter, "adapter-list");
    CHECK(dropdown.get_model()->get_n_items() >= 2);
    dropdown.set_selected(1);
    press(adapter, "adapter-connect");
    popup_closed(adapter);
    wait([&] { return snap().connected && stop.is_sensitive(); });
    CHECK(!snap().has_wisp_ext);
    wait([&] { return !widget<Gtk::Box>(page, "fw-card").get_visible() && contains(page, "需要 WispCAN"); });
    CHECK(!widget<Gtk::Button>(page, "fw-generate").get_mapped());
    click(*dynamic_cast<Gtk::Button*>(modes.get_first_child()));
    wait([&] { return label_text(bus, "slot-engine") == "主机定时" && !snap().mcu_scheduler; });
    press(bus, "slot-add");
    press(scheduler, "frame-submit");
    wait([&] { return widget<Gtk::Button>(slot, "slot-0-toggle").is_sensitive(); });
    press(slot, "slot-0-toggle");
    click(widget<Gtk::ToggleButton>(bus, "tx-disclosure"));
    wait([&] {
        return snap().slots[0].tx_ok > 0 && contains(view, "TX") &&
               widget<Gtk::Button>(bus, "slot-stop-all").is_sensitive();
    });
    click(widget<Gtk::ToggleButton>(bus, "tx-disclosure"));
    press(bus, "slot-stop-all");
    wait([&] { return !snap().slots[0].active; });
    press(slot, "slot-0-clear");
    wait([&] { return !snap().slots[0].cfg.period_us && !slot.get_visible(); });
    auto epoch = snap().capture_epoch;
    press(bus, "bus-clear");
    CHECK(snap().capture_epoch != epoch);

    // Menu dialogs open in the in-window modal host.
    CHECK(window.activate_action("win.about"));
    wait([&] { return form.is_open() && contains(form, "第三方组件"); });
    screenshot(window, "about_light.png");
    form.dismiss();
    wait([&] { return !form.is_open(); });
    CHECK(window.activate_action("win.shortcuts"));
    wait([&] { return form.is_open() && contains(form, "Ctrl + F"); });
    form.dismiss();
    wait([&] { return !form.is_open(); });
    window.close();
    CHECK(snap().shutdown_complete);
    return 0;
}
TEST_END
