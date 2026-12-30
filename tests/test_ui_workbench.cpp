#include "canopy/ui/main_window.h"
#include "canopy/ui/bus_view.h"
#include "canopy/ui/devices_view.h"
#include "canopy/ui/diagnostics_panel.h"
#include "canopy/ui/dual_track_slider.h"
#include "gtk_test_helpers.h"
#include "canopy/devices/dji_rm.h"
#include <gtkmm/headerbar.h>
#include <gtkmm/image.h>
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
} // namespace
int main() try {
    if (!gtk_init_check())
        return 77;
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
    auto& adapter = widget<AdapterPopover>(window);
    auto& pill = dynamic_cast<Gtk::ToggleButton&>(*adapter.get_parent());
    auto* wisp = find<Gtk::Label>(
        pill, [](auto& l) { return l.get_text() == "Wisp" && l.has_css_class("canopy-pill-wisp"); });
    CHECK(wisp && !wisp->get_visible());
    auto* health_button =
        find<Gtk::ToggleButton>(window, [](auto& b) { return b.has_css_class("canopy-health"); });
    auto& devices = widget<DevicesView>(window);
    auto estop = [](auto& b) { return b.has_css_class("canopy-estop"); };
    CHECK(!find<Gtk::Button>(*window.get_titlebar(), estop) && !contains(*window.get_titlebar(), "急停"));
    auto* stop_button = find<Gtk::Button>(devices, estop);
    CHECK(health_button && stop_button);
    auto& health = *health_button;
    auto& stop = *stop_button;
    auto& modes = widget<Gtk::StackSwitcher>(*window.get_titlebar());
    auto& bus = widget<BusView>(window);
    auto& diag = widget<DiagnosticsPanel>(window);
    auto& view = widget<Gtk::ColumnView>(bus);
    auto model = std::dynamic_pointer_cast<Gtk::SingleSelection>(view.get_model());
    CHECK(model);
    CHECK(!stop.is_sensitive() && !snap().connected);
    auto connect = [&](unsigned i) {
        click(pill);
        popup_ready(adapter);
        auto& dropdown = widget<Gtk::DropDown>(adapter);
        CHECK(dropdown.get_model()->get_n_items() >= 2);
        dropdown.set_selected(i);
        click(adapter, "连接");
        popup_closed(adapter);
        wait([&] { return snap().connected && stop.is_sensitive(); });
    };
    connect(0);
    wait([&] { return wisp->get_mapped() && contains(view, "0x011") && model->get_n_items() == 6; });
    CHECK(snap().has_wisp_ext && snap().config.fd && demo->bus_tx_count() == 0);
    auto first = model->get_object(0);
    settle();
    CHECK(model->get_object(0) == first);
    click(bus, "时间流");
    wait([&] { return model->get_n_items() > 6 && contains(view, "#"); });
    click(bus, "暂停显示");
    auto frozen = model->get_n_items();
    wait([&] { return snap().trace_size > frozen + 5 && contains(bus, "帧已缓存"); });
    CHECK(model->get_n_items() == frozen);
    click(bus, "暂停显示");
    wait([&] { return model->get_n_items() > frozen; });
    click(bus, "ID 聚合");
    auto& search = widget<Gtk::SearchEntry>(bus);
    search.set_text("0x011");
    wait([&] { return model->get_n_items() == 1; });
    search.set_text("host tx");
    wait([&] { return model->get_n_items() == 0; });
    search.set_text("");
    wait([&] { return model->get_n_items() == 6; });
    click(bus, "详情");
    wait([&] { return contains(bus, "达妙 MIT") && contains(bus, "B0"); });
    click(bus, "详情");
    settle();
    CHECK(demo->bus_tx_count() == 0);
    click(widget<Gtk::ToggleButton>(bus, "tx-disclosure"));
    settle();
    menu_action(view, "frame.send");
    settle();
    auto& editor = widget<Gtk::Box>(bus, "single-editor");
    CHECK(widget<Gtk::Entry>(editor).get_text() == "0x011");
    auto* data = find<Gtk::Entry>(editor, [](auto& e) { return e.get_placeholder_text() == "数据 (Hex)"; });
    CHECK(data && data->get_text().size() == 23);
    data->set_text("0Z");
    CHECK(!button(editor, "发送").is_sensitive());
    click(bus, "测试 FD 16B");
    click(editor, "发送");
    wait([&] { return contains(view, "Host TX") && contains(view, "FD BRS"); });
    menu_action(view, "frame.schedule");
    settle();
    CHECK(contains(bus, "MCU 硬件 8 槽"));
    auto& scheduler = widget<Gtk::Box>(bus, "slot-editor");
    CHECK(widget<Gtk::Entry>(scheduler).get_text() == "0x011");
    widget<Gtk::Entry>(scheduler).set_text("0x301");
    click(scheduler, "配置 (SET)");
    auto& slot = widget<Gtk::Box>(bus, "slot-0");
    wait([&] { return contains(slot, "已配置"); });
    CHECK(!snap().slots[0].active);
    click(slot, "启动");
    // Reveal the new row: the open scheduler can leave it outside the virtualized viewport.
    click(widget<Gtk::ToggleButton>(bus, "tx-disclosure"));
    wait([&] { return contains(view, "MCU Slot 0") && snap().slots[0].tx_ok > 0; });
    click(widget<Gtk::ToggleButton>(bus, "tx-disclosure"));
    gtk_test_widget_wait_for_draw(GTK_WIDGET(view.gobj()));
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
    wait([&] { return contains(devices, "被动发现 7 个候选"); });
    click(devices, "绑定 达妙 #1 (0x01/0x11)");
    wait([&] {
        return contains(devices, "未使能") && contains(devices, "FW 7018.03") &&
               button(devices, "使能").is_sensitive();
    });
    CHECK(contains(stop, "电机急停 (全部失能)") && !stop.has_css_class("canopy-estop-armed"));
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
    click(devices, "一键绑定全部");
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
    click(stop);
    CHECK(snap().estop_count == 1 && std::ranges::none_of(snap().devices, &DeviceInstanceSnapshot::enabled));
    wait([&] { return contains(devices, "急停已失能") && !stop.has_css_class("canopy-estop-armed"); });
    CHECK(!snap().motors[0].enabled && !snap().slots[0].active && !scale.is_sensitive());
    theme(window, false);
    click(health);
    wait([&] {
        return contains(diag, "ISO_EN") && contains(diag, "已开启") && contains(diag, "GetLinkDiag");
    });
    auto& alias = widget<Gtk::Entry>(diag);
    alias.set_text("Bench A");
    click(diag, "保存别名");
    CHECK(snap().device_alias == "Bench A");
    click(diag, "闪灯寻线");
    CHECK(!button(diag, "切换至 WispNative 固件").get_visible());
    click(diag, "注入 RX 溢出 (+5)");
    wait([&] { return snap().diag.rx_overruns >= 5 && contains(health, "告警"); });
    click(diag, "注入 Bus-Off");
    wait([&] { return contains(health, "Bus-Off"); });
    click(diag, "注入 Bus-Off");
    wait([&] { return !contains(health, "Bus-Off"); });
    click(devices, "使能");
    wait([&] { return snap().motors[0].enabled && stop.has_css_class("canopy-estop-armed"); });
    click(diag, "模拟断连/重连");
    wait([&] { return contains(devices, "重连已自动失能") && snap().connected; });
    CHECK(!snap().motors[0].enabled && !snap().slots[0].active);
    click(diag, "生成虚拟测试镜像");
    CHECK(contains(diag, "有效") && contains(diag, "CRC-32"));
    auto old = snap().ota_info.slot0_ver;
    auto& gate = demo->gate();
    gate.arm("ota_write_seq:64");
    click(diag, "开始一键升级");
    CHECK(gate.wait_until_hit("ota_write_seq:64", 2s));
    auto& progress = widget<Gtk::ProgressBar>(diag);
    wait([&] {
        return contains(diag, "上传中") && progress.get_fraction() > 0 && progress.get_fraction() < 1;
    });
    CHECK(!snap().channel_started && snap().ota_written == 64 * 192 && button(diag, "中止").is_sensitive());
    screenshot(window, "diagnostics_ota_light.png");
    gate.release("ota_write_seq:64");
    wait([&] { return snap().ota_phase == OtaPhase::Verified && contains(diag, "校验完成（待确认）"); });
    CHECK(!snap().ota_info.img_confirmed && snap().ota_info.slot0_ver.revision == old.revision + 1);
    click(diag, "确认新固件");
    wait([&] { return snap().ota_info.img_confirmed && contains(diag, "校验完成（已确认）"); });
    CHECK(!button(diag, "确认新固件").is_sensitive());
    click(diag, "生成虚拟测试镜像");
    gate.arm("ota_write_seq:3");
    click(diag, "开始一键升级");
    CHECK(gate.wait_until_hit("ota_write_seq:3", 2s));
    wait([&] { return button(diag, "中止").is_sensitive(); });
    click(diag, "中止");
    wait([&] { return contains(diag, "已中止") && snap().ota_phase == OtaPhase::Aborted; });
    click(health);
    click(pill);
    popup_ready(adapter);
    click(adapter, "断开");
    popup_closed(adapter);
    wait([&] { return !stop.is_sensitive(); });
    connect(1);
    click(*dynamic_cast<Gtk::Button*>(modes.get_first_child()));
    wait([&] { return contains(bus, "主机软件定时") && !snap().mcu_scheduler; });
    CHECK(!snap().has_wisp_ext && !wisp->get_visible());
    click(health);
    wait([&] { return contains(diag, "当前适配器不支持 Wisp Extension OTA"); });
    CHECK(!button(diag, "生成虚拟测试镜像").get_mapped());
    click(health);
    click(scheduler, "配置 (SET)");
    wait([&] { return button(slot, "启动").is_sensitive(); });
    click(slot, "启动");
    // Reveal the new row: the open scheduler can leave it outside the virtualized viewport.
    click(widget<Gtk::ToggleButton>(bus, "tx-disclosure"));
    wait([&] {
        return snap().slots[0].tx_ok > 0 && contains(view, "Host TX") && button(bus, "全部停止").is_sensitive();
    });
    click(widget<Gtk::ToggleButton>(bus, "tx-disclosure"));
    click(bus, "全部停止");
    wait([&] { return !snap().slots[0].active; });
    click(slot, "清空");
    wait([&] { return !snap().slots[0].cfg.period_us; });
    auto epoch = snap().capture_epoch;
    click(bus, "清空");
    CHECK(snap().capture_epoch != epoch);
    window.close();
    CHECK(snap().shutdown_complete);
    return 0;
}
TEST_END
