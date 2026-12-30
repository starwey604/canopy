#include "canopy/devices/lingkong.h"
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
    auto app = Gtk::Application::create("org.wispcan.canopy.lingkong", Gio::Application::Flags::NON_UNIQUE);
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
    auto* plugin = default_device_ui_registry().find("lingkong");
    CHECK(plugin && plugin->brand_meta().available);
    auto open = [&]() -> DeviceBindForm& {
        click(devices, "添加设备");
        auto& catalog = widget<AddDeviceCatalogView>(modal);
        auto& tile = widget<Gtk::Button>(catalog, "brand-tile-lingkong");
        CHECK(tile.is_sensitive() && contains(tile, "可用"));
        click(tile);
        auto& form = widget<DeviceBindForm>(modal);
        click(form, "扫描在线电机 (1~8)");
        return form;
    };
    open();
    modal.dismiss();
    settle(450ms);
    CHECK(!modal.is_open());
    auto& form = open();
    wait([&] { return contains(form, "#3 · V2.36 · 0x143"); });
    click(form, "#2 · V2.40 FW 2.40 · 0x142");
    auto& node = widget<Gtk::SpinButton>(form, "lingkong-node");
    auto& protocol = widget<Gtk::DropDown>(form, "lingkong-protocol");
    CHECK(node.get_value_as_int() == 2 && protocol.get_selected() == 1);
    auto* advanced = find<Gtk::Expander>(form, [](auto& w) { return w.get_label() == "高级选项"; });
    CHECK(advanced && !advanced->get_expanded());
    advanced->set_expanded(true);
    CHECK(widget<Gtk::DropDown>(form, "lingkong-ack").get_selected() == 0);
    advanced->set_expanded(false);
    click(form, "#1 · V2.40 FW 2.40 · 0x141");
    CHECK(node.get_value_as_int() == 1);
    protocol.set_selected(0); // Exercise real Auto discovery, not a forced preference.
    screenshot(window, "lingkong_scan.png");
    click(form, "绑定电机");
    CHECK(!modal.is_open());
    auto mf_id = session->snapshot().devices.at(0).instance_id;
    auto mf = [&] {
        auto s = session->snapshot();
        auto it = std::ranges::find(s.devices, mf_id, &DeviceInstanceSnapshot::instance_id);
        CHECK(it != s.devices.end());
        return std::static_pointer_cast<const LingKongState>(it->state);
    };
    auto& legacy = open();
    CHECK(!button(legacy, "绑定电机").is_sensitive());
    wait([&] { return contains(legacy, "#3 · V2.36"); });
    click(legacy, "#3 · V2.36 · 0x143");
    CHECK(widget<Gtk::DropDown>(legacy, "lingkong-protocol").get_selected() == 2);
    CHECK(widget<Gtk::SpinButton>(legacy, "lingkong-node").get_adjustment()->get_upper() == 32);
    widget<Gtk::DropDown>(legacy, "lingkong-series").set_selected(unsigned(LingKongSeries::Ms));
    CHECK(widget<Gtk::Entry>(legacy, "motor-name").get_placeholder_text() == "翎控 MS #3");
    click(legacy, "绑定电机");
    auto card = [&](const char* title) {
        return find<DeviceCardBase>(devices, [&](auto& c) { return contains(c, title); });
    };
    wait([&] { return card("翎控 MS #3") && card("MF9015-18bit-CAN") && mf()->synced; });
    auto& motor = *card("MF9015-18bit-CAN");
    auto& ms = *card("翎控 MS #3");
    CHECK(contains(motor, "V2.40") && button(motor, "电流").get_mapped());
    CHECK(contains(ms, "V2.36") && button(ms, "开环电压").get_mapped());
    CHECK(mf()->detected_protocol == LingKongProtocol::V240);
    auto& slider = widget<DualTrackSlider>(motor);
    auto& hi = widget<Gtk::Entry>(slider, "slider-bound-max");
    auto& track = widget<Gtk::Scale>(slider);
    CHECK(hi.is_sensitive() && hi.get_editable() && !track.is_sensitive());
    hi.set_text("2.5");
    g_signal_emit_by_name(hi.gobj(), "activate");
    settle();
    CHECK(track.get_adjustment()->get_upper() == 2.5);
    click(motor, "单圈位置");
    wait([&] { return !hi.get_editable(); });
    click(motor, "增量");
    auto& step = button(motor, "+ 正向步进");
    wait([&] { return step.get_mapped() && !step.is_sensitive(); });
    click(motor, "使能");
    wait([&] { return step.is_sensitive() && mf()->verified; });
    CHECK(!track.is_sensitive());
    auto before = session->snapshot().trace_sequence;
    track.set_value(1);
    auto steps = [&] {
        auto frames = session->trace_since(before, session->snapshot());
        return std::ranges::count_if(frames, [](auto& f) {
            return f.source == FrameSource::HostTx && f.id == 0x141 &&
                   (f.data[0] == 0xa7 || f.data[0] == 0xa8);
        });
    };
    settle();
    CHECK(steps() == 0);
    click(step);
    wait([&] { return steps() == 1; });
    settle(160ms);
    CHECK(steps() == 1);
    click(motor, "失能");
    wait([&] { return !mf()->enabled && !step.is_sensitive(); });
    screenshot(window, "lingkong_cards.png");
    click(motor, "详情");
    auto* detail = window.window_manager().find_device_detail(mf_id);
    CHECK(detail);
    auto& wave = widget<WaveformWidget>(*detail);
    wait([&] { return detail->get_mapped() && wave.get_width() > 0; });
    check_header(*detail);
    auto& panel = widget<DeviceDetailPanelBase>(*detail);
    CHECK(panel.supports_offline_edits());
    CHECK(contains(panel, "MF9015-18bit-CAN") && contains(panel, "V2.40"));
    CHECK(contains(panel, "持久化参数") && contains(panel, "通信与基本配置"));
    auto stream = session->device_telemetry(mf_id);
    CHECK(stream && stream->channel_count() == 8 && stream->write_seq() > 0);
    wave.set_channel_visible(7, true);
    wave.set_channel_visible(8, true);
    CHECK(wave.channel_visible(7) && !wave.channel_visible(8) && contains(wave, "温度"));
    auto& kp = widget<Gtk::SpinButton>(panel, "lk-runtime-10-Kp");
    CHECK(kp.get_value_as_int() == 100);
    kp.set_value(115);
    settle();
    click(widget<Gtk::Button>(panel, "lk-runtime-10-write"));
    wait([&] { return mf()->runtime[10].pid.kp == 115 && button(panel, "全部读取").is_sensitive(); });
    click(panel, "全部读取");
    auto* communication =
        find<Gtk::Expander>(panel, [](auto& w) { return w.get_label().raw().starts_with("通信与基本配置"); });
    CHECK(communication);
    communication->set_expanded(true);
    auto& baud = widget<Gtk::DropDown>(panel, "canBaudRate");
    wait([&] { return baud.is_sensitive() && baud.get_selected() == 4; });
    auto& driver_id = widget<Gtk::SpinButton>(panel, "driverId");
    CHECK(driver_id.get_value_as_int() == 1);
    screenshot(*detail, "lingkong_detail.png");
    auto* service = find<Gtk::Expander>(panel, [](auto& w) { return w.get_label() == "校准与高危维护"; });
    CHECK(service && !service->get_expanded());
    service->set_expanded(true);
    auto& reset = button(panel, "恢复默认编码器参数 (0x4A)");
    CHECK(!reset.is_sensitive());
    auto& unlock = widget<Gtk::CheckButton>(*service);
    unlock.set_active(true);
    click(reset);
    CHECK(contains(*service, "请确保空载、固定外壳并准备独立断电"));
    unlock.set_active(false);
    CHECK(!reset.is_sensitive() && !contains(*service, "请确保空载"));
    click(ms, "详情");
    auto* old = window.window_manager().find_device_detail(session->snapshot().devices.at(1).instance_id);
    CHECK(old);
    auto& old_panel = widget<DeviceDetailPanelBase>(*old);
    wait([&] { return contains(old_panel, "三环 PID") && button(old_panel, "全部读取").is_sensitive(); });
    CHECK(!find<Gtk::SpinButton>(old_panel, [](auto& w) { return w.get_name() == "lk-runtime-12-Kp"; }));
    auto* pid =
        find<Gtk::Expander>(old_panel, [](auto& w) { return w.get_label().raw().starts_with("三环 PID"); });
    CHECK(pid);
    pid->set_expanded(true);
    click(old_panel, "全部读取");
    auto& old_kp = widget<Gtk::SpinButton>(old_panel, "anglePid-Kp");
    wait([&] { return old_kp.is_sensitive() && old_kp.get_value_as_int() == 100; });
    old->close();
    session->disconnect();
    wait([&] { return contains(*detail, "离线") && button(panel, "应用本地配置").is_sensitive(); });
    widget<Gtk::SpinButton>(panel, "lk-period").set_value(10000);
    click(panel, "应用本地配置");
    CHECK(mf()->binding.config.control_period_us == 10000);
    click(motor, "速度");
    wait([&] { return mf()->mode == LingKongControlMode::Speed; });
    window.close();
    return 0;
}
TEST_END
