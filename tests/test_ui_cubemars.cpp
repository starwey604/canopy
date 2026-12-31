#include "canopy/devices/cubemars.h"
#include "canopy/ui/add_device_dialog.h"
#include "canopy/ui/device_detail_window.h"
#include "canopy/ui/devices_view.h"
#include "canopy/ui/dual_track_slider.h"
#include "canopy/ui/main_window.h"
#include "canopy/ui/waveform_widget.h"
#include "gtk_test_helpers.h"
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

int main() try {
    if (!gtk_init_check())
        return 77;
    gtk_test::isolate_settings();
    auto app = Gtk::Application::create("org.wispcan.canopy.cubemars", Gio::Application::Flags::NON_UNIQUE);
    CHECK(app->register_application());
    auto session = std::make_shared<CanopySession>(std::make_shared<VirtualUsbTransport>());
    CHECK(session->connect("virtual://wispcan-fd", {.fd = true}));
    MainWindow window(session);
    app->add_window(window);
    window.set_default_size(1200, 800);
    window.get_settings()->property_gtk_enable_animations() = false;
    window.present();
    widget<Gtk::StackSwitcher>(*window.get_titlebar()).get_stack()->set_visible_child("devices");
    auto& devices = widget<DevicesView>(window);
    auto& modal = widget<ModalDialogHost>(window);
    settle();

    auto* plugin = default_device_ui_registry().find("cubemars");
    CHECK(plugin && plugin->brand_meta().available);

    auto expand_group = [](Gtk::Widget& body, const char* title) -> Gtk::Expander& {
        auto* e = find<Gtk::Expander>(body, [&](auto& w) { return w.get_label().raw().starts_with(title); });
        CHECK(e && !e->get_expanded());
        e->set_expanded(true);
        return *e;
    };

    // Open Add Device -> CubeMars -> scan virtual nodes #104 (V4) and #105 (V3).
    click(devices, "添加设备");
    auto& catalog = widget<AddDeviceCatalogView>(modal);
    auto& tile = widget<Gtk::Button>(catalog, "brand-tile-cubemars");
    CHECK(tile.is_sensitive() && contains(tile, "可用"));
    click(tile);
    auto& form = widget<DeviceBindForm>(modal);
    auto& id_spin = widget<Gtk::SpinButton>(form, "cubemars-id");
    CHECK(id_spin.get_value_as_int() == 104);
    click(form, "扫描在线电机 (0x68~0x69, 1~8)");
    wait([&] { return contains(form, "#104 (0x68)") && contains(form, "#105 (0x69)"); });
    CHECK(widget<Gtk::Entry>(form, "motor-name").get_placeholder_text() == "CubeMars AK40-10 #104");
    click(form, "绑定电机");
    CHECK(!modal.is_open());

    auto id = session->snapshot().devices.at(0).instance_id;
    auto state = [&] {
        auto snap = session->snapshot();
        auto it = std::ranges::find(snap.devices, id, &DeviceInstanceSnapshot::instance_id);
        CHECK(it != snap.devices.end());
        return std::static_pointer_cast<const CubeMarsState>(it->state);
    };
    auto card = [&](const char* title) {
        return find<DeviceCardBase>(devices, [&](auto& c) { return contains(c, title); });
    };
    wait([&] { return card("CubeMars AK40-10 #104") && state()->anchored; });
    auto& cm_card = *card("CubeMars AK40-10 #104");
    wait([&] { return contains(cm_card, "V4 CAN FD") && button(cm_card, "使能").is_sensitive(); });

    // Switch through key modes and drive position in PosSpeed mode.
    for (auto [title, mode] : {std::pair{"位置速度", CubeMarsControlMode::PosSpeed},
                               {"速度", CubeMarsControlMode::Velocity},
                               {"电流", CubeMarsControlMode::Current},
                               {"占空比", CubeMarsControlMode::Duty},
                               {"刹车", CubeMarsControlMode::Brake},
                               {"位置", CubeMarsControlMode::Position}}) {
        click(cm_card, title);
        wait([&] { return state()->mode == mode; });
    }
    click(cm_card, "使能");
    auto& track = widget<Gtk::Scale>(widget<DualTrackSlider>(cm_card));
    wait([&] { return state()->enabled && track.is_sensitive(); });
    track.set_value(0.5);
    wait([&] { return state()->position_rad > 0.2; });
    click(cm_card, "失能");
    wait([&] { return !state()->enabled && !track.is_sensitive(); });

    // Open detail window: verify V4 CAN parameter read & live protocol switching to V3.
    click(cm_card, "详情");
    auto* detail = window.window_manager().find_device_detail(id);
    CHECK(detail);
    wait([&] { return detail->get_mapped() && widget<WaveformWidget>(*detail).get_width() > 0; });
    auto& panel = widget<DeviceDetailPanelBase>(*detail);
    CHECK(panel.supports_offline_edits() && contains(panel, "AK40-10") && contains(panel, "V4 CAN 参数表"));
    auto& reg_group = expand_group(panel, "通信与 CAN FD 寄存器");
    click(panel, "全部读取");
    auto& hz_spin = widget<Gtk::SpinButton>(reg_group, "CAN_HZ");
    wait([&] {
        return !state()->pending && state()->v4_params[0x03] == 50 && hz_spin.get_value_as_int() == 50 &&
               button(panel, "应用本地配置").is_sensitive();
    });

    // Switch local protocol to V3: V4 parameter panel hides and V3 0x10 frame settings appear.
    widget<Gtk::DropDown>(panel, "cm-proto").set_selected(1);
    click(panel, "应用本地配置");
    wait([&] { return state()->binding.config.protocol == CubeMarsProtocol::V3 && contains(panel, "V3 反馈报文设置"); });
    CHECK(!contains(panel, "V4 CAN 参数表"));
    CHECK(widget<Gtk::CheckButton>(panel, "cm-v3-2a").get_mapped());

    window.close();
    return 0;
}
TEST_END
