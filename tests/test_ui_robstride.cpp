#include "canopy/devices/robstride.h"
#include "canopy/ui/add_device_dialog.h"
#include "canopy/ui/device_detail_window.h"
#include "canopy/ui/devices_view.h"
#include "canopy/ui/dual_track_slider.h"
#include "canopy/ui/main_window.h"
#include "canopy/ui/waveform_widget.h"
#include "gtk_test_helpers.h"
#include <gtkmm/adjustment.h>
#include <gtkmm/application.h>
#include <gtkmm/checkbutton.h>
#include <gtkmm/dropdown.h>
#include <gtkmm/expander.h>
#include <gtkmm/settings.h>
#include <gtkmm/spinbutton.h>
#include <gtkmm/stackswitcher.h>

using namespace canopy;
using namespace canopy::ui;
using namespace gtk_test;

namespace {
void check_header(DeviceDetailWindow& window) {
    auto& header = *window.get_titlebar();
    auto* status = find<Gtk::Label>(header, [](auto& l) { return l.has_css_class("canopy-detail-status"); });
    CHECK(status);
    auto height = [&](Gtk::Widget& w) {
        graphene_rect_t rect;
        CHECK(w.get_mapped() && gtk_widget_compute_bounds(w.gobj(), header.gobj(), &rect));
        CHECK(rect.size.height > 0);
        return rect.size.height;
    };
    auto h = height(*status);
    CHECK(std::abs(h - height(button(header, "使能"))) <= 2);
    CHECK(std::abs(h - height(button(header, "急停"))) <= 2);
}
} // namespace

int main() try {
    if (!gtk_init_check())
        return 77;
    gtk_test::isolate_settings();
    auto app = Gtk::Application::create("org.wispcan.canopy.robstride", Gio::Application::Flags::NON_UNIQUE);
    CHECK(app->register_application());
    auto session = std::make_shared<CanopySession>(std::make_shared<VirtualUsbTransport>());
    CHECK(session->connect("virtual://wispcan-fd"));
    MainWindow window(session);
    app->add_window(window);
    window.set_default_size(1200, 800);
    window.get_settings()->property_gtk_enable_animations() = false;
    window.present();
    widget<Gtk::StackSwitcher>(*window.get_titlebar()).get_stack()->set_visible_child("devices");
    auto& devices = widget<DevicesView>(window);
    auto& modal = widget<ModalDialogHost>(window);
    settle();
    auto* plugin = default_device_ui_registry().find("robstride");
    CHECK(plugin && plugin->brand_meta().available);
    auto expand_group = [](Gtk::Widget& body, const char* title) -> Gtk::Expander& {
        auto* e = find<Gtk::Expander>(body, [&](auto& w) { return w.get_label().raw().starts_with(title); });
        CHECK(e && !e->get_expanded());
        e->set_expanded(true);
        return *e;
    };
    auto open = [&]() -> DeviceBindForm& {
        click(devices, "添加设备");
        auto& catalog = widget<AddDeviceCatalogView>(modal);
        auto& tile = widget<Gtk::Button>(catalog, "brand-tile-robstride");
        CHECK(tile.is_sensitive() && contains(tile, "可用"));
        click(tile);
        auto& form = widget<DeviceBindForm>(modal);
        click(form, "扫描在线电机 (0x7F, 1~16)");
        return form;
    };
    auto& preview = open();
    for (auto op : {rs::Comm::Feedback, rs::Comm::ActiveReport}) {
        CHECK(preview.prefill(rs::feedback(op, 7, 42, {}, {})));
        CHECK(widget<Gtk::SpinButton>(preview, "robstride-id").get_value_as_int() == 7);
        CHECK(widget<Gtk::SpinButton>(preview, "robstride-host").get_value_as_int() == 42);
    }
    CHECK(preview.prefill(rs::frame(rs::Comm::GetDeviceId, 12, 0xfe)));
    CHECK(widget<Gtk::SpinButton>(preview, "robstride-id").get_value_as_int() == 12);
    CHECK(widget<Gtk::SpinButton>(preview, "robstride-host").get_value_as_int() == 42);
    modal.dismiss();
    settle(450ms);
    CHECK(!modal.is_open());
    auto& form = open();
    auto& node = widget<Gtk::SpinButton>(form, "robstride-id");
    auto& host = widget<Gtk::SpinButton>(form, "robstride-host");
    CHECK(node.get_value_as_int() == 127 && host.get_value_as_int() == 253);
    constexpr auto el_chip = "#127 (0x7F) · UID 0500454C0500007F";
    constexpr auto rs_chip = "#1 (0x01) · UID 0000525300000001";
    wait([&] { return contains(form, el_chip) && contains(form, rs_chip); });
    click(form, rs_chip);
    CHECK(node.get_value_as_int() == 1);
    click(form, el_chip);
    CHECK(node.get_value_as_int() == 127);
    host.set_value(127);
    CHECK(!button(form, "绑定电机").is_sensitive());
    host.set_value(253);
    auto& advanced = expand_group(form, "高级选项");
    auto& custom = widget<Gtk::CheckButton>(advanced);
    auto& torque = widget<Gtk::SpinButton>(advanced, "T_MAX");
    CHECK(!torque.is_sensitive() && torque.get_value() == 6);
    custom.set_active(true);
    CHECK(torque.is_sensitive());
    torque.set_value(4);
    custom.set_active(false);
    CHECK(torque.get_value() == 6);
    advanced.set_expanded(false);
    CHECK(widget<Gtk::Entry>(form, "motor-name").get_placeholder_text() == "灵足 EL05 #127");
    screenshot(window, "robstride_scan.png");
    click(form, "绑定电机");
    CHECK(!modal.is_open());
    auto id = session->snapshot().devices.at(0).instance_id;
    auto state = [&] {
        auto snap = session->snapshot();
        auto it = std::ranges::find(snap.devices, id, &DeviceInstanceSnapshot::instance_id);
        CHECK(it != snap.devices.end());
        return std::static_pointer_cast<const RobStrideState>(it->state);
    };
    auto& second = open();
    CHECK(!button(second, "绑定电机").is_sensitive());
    wait([&] { return contains(second, rs_chip); });
    click(second, rs_chip);
    widget<Gtk::DropDown>(second, "robstride-model").set_selected(unsigned(RobStrideModel::RS00));
    CHECK(widget<Gtk::Entry>(second, "motor-name").get_placeholder_text() == "灵足 RS00 #1");
    click(second, "绑定电机");

    auto card = [&](const char* title) {
        return find<DeviceCardBase>(devices, [&](auto& c) { return contains(c, title); });
    };
    wait([&] { return card("灵足 EL05 #127") && card("灵足 RS00 #1") && state()->synced; });
    auto& motor = *card("灵足 EL05 #127");
    wait([&] { return contains(motor, "FW 1.0.6.1") && button(motor, "使能").is_sensitive(); });
    CHECK(contains(motor, "EL05") && contains(motor, "前馈转矩 (N·m)"));
    CHECK(button(motor, "运控 MIT").get_mapped());
    auto& slider = widget<DualTrackSlider>(motor);
    auto& hi = widget<Gtk::Entry>(slider, "slider-bound-max");
    auto& track = widget<Gtk::Scale>(slider);
    CHECK(hi.is_sensitive() && hi.get_editable() && !track.is_sensitive());
    hi.set_text("2.5");
    g_signal_emit_by_name(hi.gobj(), "activate");
    settle();
    CHECK(track.get_adjustment()->get_upper() == 2.5);
    using Mode = RobStrideControlMode;
    auto select = [&](const char* name, Mode mode, const char* field) {
        click(motor, name);
        wait([&] {
            auto m = state();
            return m->mode == mode && !m->pending && contains(motor, field) &&
                   button(motor, name).is_sensitive();
        });
    };
    select("位置 CSP", Mode::PositionCSP, "速度上限 (rad/s)");
    CHECK(button(motor, "设零").is_sensitive());
    select("位置 PP", Mode::PositionPP, "减速度 (rad/s²)");
    CHECK(!button(motor, "设零").is_sensitive());
    CHECK(button(motor, "设零").get_tooltip_text() == "PP 模式不支持标零");
    select("位置 CSP", Mode::PositionCSP, "速度上限 (rad/s)");
    click(motor, "使能");
    wait([&] { return state()->enabled && track.is_sensitive(); });
    auto stream = session->device_telemetry(id);
    CHECK(stream && stream->channel_count() == 8);
    auto before = stream->write_seq();
    track.set_value(.25);
    wait([&] { return state()->position > .1 && stream->write_seq() > before && contains(motor, "48.0 V"); });
    CHECK(std::abs(state()->csp.p_des - .25) < .001);
    click(motor, "失能");
    wait([&] { return !state()->enabled && !track.is_sensitive(); });
    screenshot(window, "robstride_cards.png");

    click(motor, "详情");
    auto* detail = window.window_manager().find_device_detail(id);
    CHECK(detail);
    auto& wave = widget<WaveformWidget>(*detail);
    wait([&] { return detail->get_mapped() && wave.get_width() > 0; });
    check_header(*detail);
    auto& panel = widget<DeviceDetailPanelBase>(*detail);
    CHECK(panel.supports_offline_edits() && contains(panel, "EL05") && contains(panel, "1.0.6.1"));
    CHECK(contains(panel, "48.0 V") && contains(panel, "0500454C0500007F"));
    wave.set_channel_visible(7, true);
    wave.set_channel_visible(8, true);
    CHECK(wave.channel_visible(7) && !wave.channel_visible(8) && contains(wave, "温度"));
    click(panel, "开启主动上报");
    wait([&] {
        return state()->active_report && contains(panel, "关闭主动上报") && contains(motor, "主动上报") &&
               button(panel, "全部读取").is_sensitive();
    });
    auto& pid = expand_group(panel, "三环 PID 与滤波");
    click(panel, "全部读取");
    auto& kp = widget<Gtk::SpinButton>(pid, "loc_kp");
    wait([&] {
        auto m = state();
        return !m->pending && m->params[0x2d] && kp.is_sensitive() && kp.get_value() == 40;
    });
    auto& write = widget<Gtk::Button>(pid, "loc_kp-write");
    kp.set_value(42.5);
    wait([&] { return write.has_css_class("canopy-dirty"); });
    CHECK(write.get_label() == "写 RAM");
    click(write);
    wait([&] {
        return state()->params[0x1e] == 42.5 && write.is_sensitive() && !write.has_css_class("canopy-dirty");
    });
    screenshot(*detail, "robstride_detail.png");
    click(panel, "关闭主动上报");
    wait([&] {
        return !state()->active_report && !contains(motor, "主动上报") &&
               button(panel, "保存到 Flash").is_sensitive();
    });
    click(panel, "保存到 Flash");
    CHECK(contains(panel, "确认将设备 RAM 参数保存到 Flash"));
    click(panel, "取消");
    auto& service = expand_group(panel, "通信变更与高危维护");
    auto& new_id = widget<Gtk::SpinButton>(service, "rs-new-id");
    new_id.set_value(1);
    CHECK(!button(service, "修改 CAN ID").is_sensitive());
    new_id.set_value(2);
    CHECK(button(service, "修改 CAN ID").is_sensitive());
    auto& change = button(service, "切换通信协议 (Type 25)");
    CHECK(!change.is_sensitive());
    auto& unlock = widget<Gtk::CheckButton>(service);
    unlock.set_active(true);
    click(change);
    CHECK(contains(service, "当前驱动可能无法再连接电机"));
    unlock.set_active(false);
    CHECK(!change.is_sensitive() && !contains(service, "当前驱动可能无法再连接电机"));
    session->disconnect();
    wait([&] { return contains(*detail, "离线") && button(panel, "应用本地配置").is_sensitive(); });
    CHECK(!button(panel, "全部读取").is_sensitive());
    widget<Gtk::SpinButton>(panel, "rs-period").set_value(10000);
    click(panel, "应用本地配置");
    CHECK(state()->binding.config.control_period_us == 10000);
    select("电流", Mode::Current, "目标电流 (A)");
    select("速度", Mode::Velocity, "电流上限 (A)");
    CHECK(!track.is_sensitive());
    detail->close();

    // CyberGear first-class UI flow: brand tile, scan, 4-mode card, and protocol-specific detail panel.
    CHECK(session->connect("virtual://wispcan-fd"));
    auto* cg_plugin = default_device_ui_registry().find("cybergear");
    CHECK(cg_plugin && cg_plugin->brand_meta().available);
    click(devices, "添加设备");
    auto& cg_catalog = widget<AddDeviceCatalogView>(modal);
    auto& cg_tile = widget<Gtk::Button>(cg_catalog, "brand-tile-cybergear");
    CHECK(cg_tile.is_sensitive() && contains(cg_tile, "可用"));
    click(cg_tile);
    auto& cg_form = widget<DeviceBindForm>(modal);
    CHECK(!find<Gtk::DropDown>(cg_form, [](auto& d) { return d.get_name() == "robstride-model"; }));
    click(cg_form, "扫描在线电机 (0x7F, 1~16)");
    constexpr auto cg_chip = "#2 (0x02) · UID 0000434700000002";
    wait([&] { return contains(cg_form, cg_chip); });
    click(cg_form, cg_chip);
    CHECK(widget<Gtk::SpinButton>(cg_form, "cybergear-id").get_value_as_int() == 2);
    CHECK(widget<Gtk::Entry>(cg_form, "motor-name").get_placeholder_text() == "小米 CyberGear #2");
    click(cg_form, "绑定电机");
    CHECK(!modal.is_open());

    auto cg_id = session->snapshot().devices.back().instance_id;
    auto cg_state = [&] {
        auto snap = session->snapshot();
        auto it = std::ranges::find(snap.devices, cg_id, &DeviceInstanceSnapshot::instance_id);
        CHECK(it != snap.devices.end());
        return std::static_pointer_cast<const RobStrideState>(it->state);
    };
    wait([&] { return card("小米 CyberGear #2") && cg_state()->synced; });
    auto& cg_card = *card("小米 CyberGear #2");
    wait([&] { return button(cg_card, "使能").is_sensitive(); });
    CHECK(button(cg_card, "位置").get_mapped());
    CHECK(!find<Gtk::Button>(cg_card, [](auto& b) {
        return b.get_label() == "位置 CSP" || b.get_label() == "位置 PP";
    }));
    click(cg_card, "速度");
    wait([&] {
        return cg_state()->mode == Mode::Velocity && !cg_state()->pending &&
               contains(cg_card, "电流上限 (A)") && button(cg_card, "位置").is_sensitive();
    });
    CHECK(!contains(cg_card, "加速度 (rad/s²)"));
    click(cg_card, "位置");
    wait([&] {
        return cg_state()->mode == Mode::PositionPP && !cg_state()->pending &&
               contains(cg_card, "速度上限 (rad/s)") && button(cg_card, "设零").is_sensitive() &&
               button(cg_card, "使能").is_sensitive();
    });
    click(cg_card, "使能");
    auto& cg_track = widget<Gtk::Scale>(widget<DualTrackSlider>(cg_card));
    wait([&] { return cg_state()->enabled && cg_track.is_sensitive(); });
    cg_track.set_value(.3);
    wait([&] { return cg_state()->position > .1 && contains(cg_card, "24.0 V"); });
    click(cg_card, "失能");
    wait([&] { return !cg_state()->enabled; });

    click(cg_card, "详情");
    auto* cg_detail = window.window_manager().find_device_detail(cg_id);
    CHECK(cg_detail);
    wait([&] { return cg_detail->get_mapped() && widget<WaveformWidget>(*cg_detail).get_width() > 0; });
    auto& cg_panel = widget<DeviceDetailPanelBase>(*cg_detail);
    CHECK(contains(cg_panel, "CyberGear · 7.75:1") && contains(cg_panel, "0000434700000002"));
    CHECK(!contains(cg_panel, "保存到 Flash") && !contains(cg_panel, "开启主动上报"));
    auto& cg_service = expand_group(cg_panel, "通信变更与高危维护");
    CHECK(contains(cg_service, "修改波特率 (Type 22") && !contains(cg_service, "切换通信协议"));
    auto& cg_rot_group = expand_group(cg_panel, "圈数与遥测参数");
    click(cg_panel, "全部读取");
    auto& rot_spin = widget<Gtk::SpinButton>(cg_rot_group, "rotation");
    wait([&] { return !cg_state()->pending && rot_spin.is_sensitive(); });
    window.close();
    return 0;
}
TEST_END
