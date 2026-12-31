#include "canopy/ui/add_device_dialog.h"
#include "canopy/devices/dji_rm.h"
#include "canopy/ui/device_detail_window.h"
#include "canopy/ui/devices_view.h"
#include "canopy/ui/dual_track_slider.h"
#include "canopy/ui/main_window.h"
#include "canopy/ui/mode_segmented_bar.h"
#include "canopy/ui/waveform_widget.h"
#include "gtk_test_helpers.h"
#include <cmath>
#include <giomm/listmodel.h>
#include <gtkmm/adjustment.h>
#include <gtkmm/application.h>
#include <gtkmm/entry.h>
#include <gtkmm/expander.h>
#include <gtkmm/settings.h>
#include <gtkmm/spinbutton.h>
#include <gtkmm/stackswitcher.h>
#include <gtkmm/stringlist.h>
#include <gtkmm/version.h>

using namespace canopy;
using namespace canopy::ui;
using namespace gtk_test;
namespace {
void key(MainWindow& window, guint value) {
    auto list = window.observe_controllers();
    for (unsigned i = 0; i < list->get_n_items(); ++i) {
        auto item = list->get_object(i);
        auto* controller = GTK_EVENT_CONTROLLER(item->gobj());
        if (g_strcmp0(gtk_event_controller_get_name(controller), "modal-keys") != 0)
            continue;
        CHECK(gtk_event_controller_get_propagation_phase(controller) == GTK_PHASE_CAPTURE);
        gboolean handled = false;
        g_signal_emit_by_name(controller, "key-pressed", value, 0u, 0u, &handled);
        CHECK(handled);
        return;
    }
    throw std::runtime_error("Missing modal key controller");
}
void backdrop(ModalDialogHost& modal, bool start_inside, bool end_inside) {
    auto& scrim = widget<Gtk::Box>(modal, "modal-scrim");
    auto list = scrim.observe_controllers();
    for (unsigned i = 0; i < list->get_n_items(); ++i) {
        auto item = list->get_object(i);
        if (!GTK_IS_GESTURE_CLICK(item->gobj()))
            continue;
        auto emit = [&](const char* signal, bool inside) {
            g_signal_emit_by_name(item->gobj(), signal, 1, inside ? scrim.get_width() / 2. : 1.,
                                  inside ? scrim.get_height() / 2. : 1.);
        };
        emit("pressed", start_inside);
        emit("released", end_inside);
        return;
    }
    throw std::runtime_error("Missing backdrop gesture");
}
void check_header(DeviceDetailWindow& detail) {
    auto& header = *detail.get_titlebar();
    auto* pill = find<Gtk::Label>(header, [](auto& l) { return l.has_css_class("canopy-detail-status"); });
    CHECK(pill && pill->get_parent()->has_css_class("canopy-detail-actions"));
    CHECK(pill->get_parent()->get_margin_end() == 8);
    auto bounds = [&](Gtk::Widget& w) {
        graphene_rect_t rect;
        CHECK(w.get_mapped() && gtk_widget_compute_bounds(w.gobj(), header.gobj(), &rect));
        CHECK(rect.size.height > 0);
        return rect;
    };
    auto status = bounds(*pill);
    auto enable = bounds(widget<Gtk::ToggleButton>(header));
    auto stop = bounds(button(header, "急停"));
    CHECK(std::abs(status.size.height - enable.size.height) <= 2);
    CHECK(std::abs(status.size.height - stop.size.height) <= 2);
    CHECK(enable.origin.x - (status.origin.x + status.size.width) >= 4);
    CHECK(stop.origin.x - (enable.origin.x + enable.size.width) >= 4);
}
void enter(Gtk::Entry& entry, const char* value) {
    entry.set_text(value);
    g_signal_emit_by_name(entry.gobj(), "activate");
}
void controls(ModalDialogHost& modal) {
    auto* page = Gtk::make_managed<Gtk::Box>(Gtk::Orientation::VERTICAL);
    ModeSegmentedBar bar{"电流", "速度", "位置", "MIT"};
    DualTrackSlider slider(SliderConfig{});
    page->append(bar);
    page->append(slider);
    int closed = 0;
    modal.open(*page, {.title = "控制", .subtitle = "", .close_on_backdrop_click = false, .on_closed = [&] {
                           ++closed;
                       }});
    wait([&] { return page->get_width() > 0; });
    int commands = 0, selected = -1;
    bar.selected.connect([&](int value) {
        selected = value;
        ++commands;
    });
    bar.set_active_index(2);
    bar.set_item_sensitive(3, false);
    bar.set_item_tooltip(3, "MIT");
    bar.set_item_label(0, "电压");
    CHECK(!button(bar, "MIT").is_sensitive() && button(bar, "MIT").get_tooltip_text() == "MIT");
    CHECK(bar.active_index() == 2 && commands == 0);
    click(bar, "速度");
    CHECK(bar.active_index() == 1 && selected == 1 && commands == 1);
    click(bar, "电压");
    CHECK(bar.active_index() == 0 && selected == 0 && commands == 2);
    slider.changed.connect([&](double) { ++commands; });
    slider.update(10., 2., true);
    SliderConfig cfg{
        .min = -3., .max = 3., .step = .05, .page_step = .5, .precision = 2, .unit = "A", .caption = "电流"};
    slider.configure(cfg);
    slider.configure(cfg);
    slider.update(1.25, -.5, true);
    auto& scale = widget<Gtk::Scale>(slider);
    auto adj = scale.get_adjustment();
    CHECK(adj->get_lower() == -3. && adj->get_upper() == 3. && adj->get_step_increment() == .05);
    CHECK(adj->get_page_increment() == .5 && scale.get_value() == 1.25 && commands == 2);
    CHECK(contains(slider, "电流 · A") && contains(slider, "+1.25 A") && contains(slider, "-0.50 A"));
    scale.set_value(2.);
    CHECK(commands == 3);
    auto& lo = widget<Gtk::Entry>(slider, "slider-bound-min");
    auto& hi = widget<Gtk::Entry>(slider, "slider-bound-max");
    int edits = 0;
    slider.bounds_changed.connect([&](double min, double max) {
        CHECK(adj->get_lower() == min && adj->get_upper() == max);
        ++edits;
    });
    cfg.hard_min = -5;
    cfg.hard_max = 5;
    slider.configure(cfg);
    CHECK(lo.get_text() == "-3.00" && hi.get_text() == "+3.00" && !edits);
    enter(hi, "  +1.5 ");
    CHECK(edits == 1 && adj->get_upper() == 1.5 && scale.get_value() == 1.5 && commands == 3);
    enter(lo, "-10");
    enter(hi, "100");
    CHECK(edits == 3 && adj->get_lower() == -5 && adj->get_upper() == 5);
    for (auto invalid : {"5", "abc", "NaN", "-inf", "1.2x"}) {
        lo.set_text(invalid);
        CHECK(lo.has_css_class("canopy-invalid"));
        g_signal_emit_by_name(lo.gobj(), "activate");
        CHECK(!lo.has_css_class("canopy-invalid") && lo.get_text() == "-5.00" && edits == 3);
    }
    CHECK(lo.grab_focus());
    lo.set_text("-2.25");
    slider.configure(cfg);
    slider.update(0, {}, false);
    CHECK(lo.get_text() == "-2.25" && hi.get_text() == "+3.00" && edits == 3);
    CHECK(hi.grab_focus());
    CHECK(adj->get_lower() == -2.25 && edits == 4 && commands == 3);
    CHECK(button(bar, "电压").grab_focus());
    cfg.editable_bounds = false;
    slider.configure(cfg);
    CHECK(!lo.get_editable() && !hi.get_can_focus() && edits == 4 && commands == 3);
    backdrop(modal, false, false);
    CHECK(modal.is_open());
    modal.dismiss();
    CHECK(closed == 1 && modal.depth() == 0);
}

void theme(MainWindow& window, bool dark) {
    auto settings = window.get_settings();
#if GTKMM_CHECK_VERSION(4, 20, 0)
    settings->property_gtk_interface_color_scheme() =
        dark ? Gtk::InterfaceColorScheme::DARK : Gtk::InterfaceColorScheme::LIGHT;
#else
    settings->property_gtk_theme_name() = "Default";
    settings->property_gtk_application_prefer_dark_theme() = dark;
#endif
}
void blur_snapshot(BlurContainer& blur) {
    bool enabled = blur.blur_enabled();
    if (std::string_view(G_OBJECT_TYPE_NAME(blur.get_display()->gobj())) == "GdkBroadwayDisplay")
        CHECK(!enabled);
    blur.set_blur_enabled(true);
    auto* widget = GTK_WIDGET(blur.gobj());
    gtk_test_widget_wait_for_draw(widget);
    auto* paintable = gtk_widget_paintable_new(widget);
    auto* snapshot = gtk_snapshot_new();
    gdk_paintable_snapshot(paintable, GDK_SNAPSHOT(snapshot), blur.get_width(), blur.get_height());
    auto* node = gtk_snapshot_free_to_node(snapshot);
    CHECK(node);
    gsk_render_node_unref(node);
    g_object_unref(paintable);
    blur.set_blur_enabled(enabled);
}
} // namespace

int main() try {
    if (!gtk_init_check())
        return 77;
    gtk_test::isolate_settings();
    auto app = Gtk::Application::create("org.wispcan.canopy.dialogs", Gio::Application::Flags::NON_UNIQUE);
    CHECK(app->register_application());
    auto session = std::make_shared<CanopySession>(std::make_shared<VirtualUsbTransport>());
    const auto adapter = "virtual://wispcan-fd";
    CHECK(session->connect(adapter));
    auto snap = [&] {
        return session->snapshot();
    };
    MainWindow window(session);
    app->add_window(window);
    window.get_settings()->property_gtk_enable_animations() = false;
    theme(window, true);
    window.present();
    auto& modal = widget<ModalDialogHost>(window);
    auto& blur = modal.blur_container();
    auto& modes = widget<Gtk::StackSwitcher>(*window.get_titlebar());
    auto& devices = widget<DevicesView>(window);
    modes.get_stack()->set_visible_child("devices");
    settle();
    controls(modal);
    auto& add = button(devices, "添加设备");
    window.get_settings()->property_gtk_enable_animations() = true;
    click(add);
    wait([&] { return blur.blur_radius() == ModalDialogHost::kTargetBlurRadius; });
    click(widget<Gtk::Button>(modal, "brand-tile-damiao"));
    auto& stack = widget<Gtk::Stack>(*modal.current_content()->get_parent());
    wait([&] { return !stack.get_transition_running(); });
    modal.pop();
    wait([&] { return !stack.get_transition_running(); });
    CHECK(stack.get_first_child() == stack.get_last_child() && modal.depth() == 1);
    modal.dismiss();
    wait([&] { return !modal.is_open(); });
    CHECK(blur.blur_radius() == 0.);
    window.get_settings()->property_gtk_enable_animations() = false;
    add.grab_focus();
    click(add);
    CHECK(modal.is_open() && modal.depth() == 1 && blur.blur_radius() == ModalDialogHost::kTargetBlurRadius);
    CHECK(!blur.get_can_target() && !blur.get_can_focus() && !modes.get_can_target());
    CHECK(modes.has_css_class("canopy-bar-dimmed"));
    blur_snapshot(blur);
    auto& frame = widget<Gtk::Box>(modal, "modal-dialog");
    for (int i = 0; i < 12; ++i) {
        key(window, i < 6 ? GDK_KEY_Tab : GDK_KEY_ISO_Left_Tab);
        CHECK(window.get_focus() && window.get_focus()->is_ancestor(frame));
    }
    backdrop(modal, true, true);
    backdrop(modal, true, false);
    backdrop(modal, false, true);
    CHECK(modal.is_open());
    backdrop(modal, false, false);
    CHECK(!modal.is_open() && blur.blur_radius() == 0. && blur.get_can_target() && blur.get_can_focus());
    CHECK(!modes.has_css_class("canopy-bar-dimmed") && modes.get_can_target() && window.get_focus() == &add);

    click(add);
    auto& catalog = widget<AddDeviceCatalogView>(modal);
    auto& search = widget<Gtk::SearchEntry>(catalog, "brand-search");
    auto& grid = widget<Gtk::FlowBox>(catalog, "brand-grid");
    wait([&] { return catalog.get_mapped() && grid.get_width() > 0; });
    screenshot(window, "add_device_catalog_dark.png");
    auto& dm = widget<Gtk::Button>(grid, "brand-tile-damiao");
    auto& dji = widget<Gtk::Button>(grid, "brand-tile-dji_rm");
    CHECK(dm.is_sensitive() && dji.is_sensitive());
    auto visible = [&] {
        int count = 0;
        for (auto* w = grid.get_first_child(); w; w = w->get_next_sibling())
            count += w->get_visible();
        return count;
    };
    CHECK(visible() == 9);
    auto& cg = widget<Gtk::Button>(grid, "brand-tile-cybergear");
    auto& cm = widget<Gtk::Button>(grid, "brand-tile-cubemars");
    CHECK(cg.is_sensitive() && contains(cg, "可用") && cm.is_sensitive() && contains(cm, "可用"));
    for (auto id : {"odrive", "moteus", "vesc"}) {
        auto& tile = widget<Gtk::Button>(grid, (std::string("brand-tile-") + id).c_str());
        CHECK(!tile.is_sensitive() && contains(tile, "敬请期待"));
    }
    search.set_text("dji");
    CHECK(visible() == 1 && dji.get_visible() && !dm.get_visible());
    search.set_text("no-match");
    CHECK(!visible() && contains(catalog, "未找到匹配的电机品牌"));
    search.set_text("");
    click(catalog, "仅看可用");
    CHECK(visible() == 6);
    click(catalog, "仅看可用");
    CHECK(visible() == 9);
    click(dm);
    CHECK(modal.depth() == 2 && button(modal, "← 返回").get_mapped());
    click(modal, "← 返回");
    CHECK(modal.current_content() == &catalog && modal.depth() == 1);
    click(dji);
    key(window, GDK_KEY_Escape);
    CHECK(modal.current_content() == &catalog && modal.depth() == 1);
    key(window, GDK_KEY_Escape);
    CHECK(!modal.is_open());

    auto select = [&](const char* tile) {
        click(add);
        click(widget<Gtk::Button>(modal, tile));
        CHECK(modal.depth() == 2 && dynamic_cast<DeviceBindForm*>(modal.current_content()));
    };
    select("brand-tile-damiao");
    CHECK(!find<Gtk::DropDown>(*modal.current_content(), [](auto&) { return true; }));
    CHECK(widget<Gtk::Entry>(modal, "motor-rx").get_text() == "0x00");
    auto& esc = widget<Gtk::Entry>(modal, "motor-tx");
    esc.set_text("0x4ff");
    CHECK(!button(modal, "确认添加").is_sensitive());
    esc.set_text("2");
    CHECK(widget<Gtk::Entry>(modal, "motor-name").get_text() == "达妙 #2");
    esc.set_text("0x01");
    widget<Gtk::Entry>(modal, "motor-rx").set_text("0x11");
    click(modal, "确认添加");
    CHECK(!modal.is_open() && snap().devices.size() == 1);
    auto dm_id = snap().devices.front().instance_id;
    select("brand-tile-dji_rm");
    auto& form = *modal.current_content();
    auto& model = widget<Gtk::DropDown>(form);
    auto& esc_id = widget<Gtk::SpinButton>(form, "dji-id");
    CHECK(model.get_selected() == 1 && model.get_model()->get_n_items() == 4);
    model.set_selected(0);
    esc_id.set_value(8);
    CHECK(contains(form, "0x208") && contains(form, "DATA[6..7]") && contains(form, "0.1800"));
    model.set_selected(2);
    CHECK(esc_id.get_value() == 7 && contains(form, "0x2FE") && contains(form, "0x20B"));
    CHECK(contains(form, "RoboMaster Assistant"));
    model.set_selected(3);
    CHECK(contains(form, "0x2FF") && contains(form, "0.7410") && contains(form, "橙灯常亮"));
    model.set_selected(1);
    esc_id.set_value(2);
    CHECK(contains(form, "0x200") && contains(form, "DATA[2..3]") && contains(form, "0x202"));
    screenshot(window, "dji_bind_dark.png");
    click(modal, "确认绑定");
    CHECK(!modal.is_open() && snap().devices.size() == 2);
    auto snapshot = snap();
    auto it = std::ranges::find(snapshot.devices, "C620/M3508", &DeviceInstanceSnapshot::model);
    CHECK(it != snapshot.devices.end() && it->claimed_tx_slots.size() == 1 &&
          it->claimed_tx_slots[0].offset == 2);
    auto dji_id = it->instance_id;
    CHECK(it->telemetry && it->telemetry->channel_count() == 10);
    auto other = session->bind_device("dji_rm", "other", DjiBindConfig{DjiModel::C620_M3508, 5});
    CHECK(other);
    select("brand-tile-dji_rm");
    auto& conflict = *modal.current_content();
    auto& choice = widget<Gtk::DropDown>(conflict);
    widget<Gtk::SpinButton>(conflict, "dji-id").set_value(1);
    choice.set_selected(2);
    CHECK(!button(conflict, "确认绑定").is_sensitive() && contains(conflict, "RX 反馈 ID 冲突"));
    choice.set_selected(3);
    CHECK(!button(conflict, "确认绑定").is_sensitive() && contains(conflict, "TX 槽位冲突"));
    widget<Gtk::SpinButton>(conflict, "dji-id").set_value(2);
    CHECK(button(conflict, "确认绑定").is_sensitive() && contains(conflict, "共享发送帧"));
    click(conflict, "取消");
    CHECK(session->unbind_device(other));
    auto card = [&](const char* model) {
        return find<DeviceCardBase>(devices, [&](auto& c) { return contains(c, model); });
    };
    wait([&] { return card("达妙 #1") && card("M3508") && card("M3508")->get_width() > 0; });
    for (auto* c : {card("达妙 #1"), card("M3508")}) {
        graphene_rect_t bounds;
        CHECK(gtk_widget_compute_bounds(GTK_WIDGET(c->gobj()), GTK_WIDGET(devices.gobj()), &bounds));
        CHECK(bounds.size.width > devices.get_width() - 60);
    }
    auto& dji_card = *card("M3508");
    auto& dji_modes = widget<ModeSegmentedBar>(dji_card);
    auto& dji_stack = widget<Gtk::Stack>(dji_card, "dji-mode-params");
    auto& dji_track = widget<DualTrackSlider>(dji_card);
    auto dji_adj = widget<Gtk::Scale>(dji_track).get_adjustment();
    CHECK(dji_adj->get_lower() == -20 && dji_adj->get_upper() == 20);
    auto dji_state = [&] {
        auto current = snap();
        auto dev = std::ranges::find(current.devices, dji_id, &DeviceInstanceSnapshot::instance_id);
        CHECK(dev != current.devices.end());
        return std::static_pointer_cast<const DjiState>(dev->state);
    };
    for (auto [title, page, units] : {std::tuple{"速度", "vel", "目标转速 · rad/s"},
                                      {"位置", "pos", "位置目标 · rad"},
                                      {"MIT", "mit", "MIT 位置目标 · rad"},
                                      {"电流", "direct", "安全限流 · A"}}) {
        click(dji_modes, title);
        wait([&] { return dji_stack.get_visible_child_name() == page && contains(dji_track, units); });
        CHECK(!widget<Gtk::Scale>(dji_track).is_sensitive() && dji_state()->raw_tx_cmd == 0);
        if (dji_state()->mode == DjiControlMode::Velocity) {
            CHECK(std::abs(dji_adj->get_upper() - 49.1) < .2);
            auto& hi = widget<Gtk::Entry>(dji_track, "slider-bound-max");
            CHECK(hi.is_sensitive());
            enter(hi, "120");
            CHECK(dji_adj->get_upper() == 120);
            auto& target = widget<Gtk::SpinButton>(*dji_stack.get_visible_child());
            CHECK(target.get_adjustment()->get_upper() == 1e6);
        }
    }
    CHECK(dji_adj->get_upper() == 20);
    click(dji_modes, "速度");
    wait([&] { return dji_stack.get_visible_child_name() == "vel" && dji_adj->get_upper() == 120; });
    click(dji_modes, "电流");
    wait([&] { return dji_stack.get_visible_child_name() == "direct"; });
    auto& wm = window.window_manager();
    CHECK(!wm.open_device_detail(UINT64_MAX, snap()));
    auto& dm_card = *card("达妙 #1");
    auto& mode_bar = widget<ModeSegmentedBar>(dm_card);
    auto& pages = widget<Gtk::Stack>(dm_card, "damiao-mode-params");
    auto& dm_track = widget<DualTrackSlider>(dm_card);
    auto dm_adj = widget<Gtk::Scale>(dm_track).get_adjustment();
    auto& dm_hi = widget<Gtk::Entry>(dm_track, "slider-bound-max");
    auto dm_state = [&] { return std::static_pointer_cast<const DamiaoState>(snap().devices.front().state); };
    wait([&] { return contains(dm_card, "FW 7018.03") && mode_bar.is_sensitive(); });
    CHECK(dm_state()->control_period_us == 1000 && pages.get_visible_child_name() == "mit");
    for (auto [label, page] : {std::pair{"位置速度", "pos_vel"}, {"速度", "vel"},
                               {"力位混控", "force_pos"}, {"MIT", "mit"}}) {
        click(mode_bar, label);
        wait([&] { return pages.get_visible_child_name() == page && mode_bar.is_sensitive(); });
        CHECK(!dm_state()->enabled);
        auto m = dm_state();
        if (m->mode == DamiaoControlMode::Vel) {
            double v = m->has_param(6) ? m->param_float(6) : m->profile.soft_limits.v_max;
            CHECK(dm_adj->get_upper() == v);
        } else {
            CHECK(dm_adj->get_upper() == m->profile.soft_limits.p_max);
        }
        enter(dm_hi, "80");
        CHECK(dm_adj->get_upper() == (m->mode == DamiaoControlMode::Mit ? m->profile.soft_limits.p_max : 80));
    }
    click(widget<Gtk::Button>(dm_card, "motor-detail"));
    auto* detail = wm.find_device_detail(dm_id);
    CHECK(detail && wm.open_detail_count() == 1);
    auto& wave = widget<WaveformWidget>(*detail);
    wait([&] { return detail->get_mapped() && wave.get_width() > 0; });
    check_header(*detail);
    CHECK(!gtk_window_get_transient_for(detail->gobj()) && !detail->get_modal());
    CHECK(detail->has_css_class("canopy") && detail->has_css_class("canopy-dark"));
    CHECK(widget<Gtk::Paned>(*detail).get_end_child() == &wave &&
          wave.get_width() >= detail->get_width() * .55);
    auto& timeout = widget<Gtk::SpinButton>(*detail, "TIMEOUT");
    wait([&] { return dm_state()->all_params_loaded && timeout.is_sensitive(); });
    timeout.set_value(500.);
    CHECK(timeout.get_parent()->has_css_class("canopy-param-dirty"));
    click(*detail, "写入修改 (1)");
    wait([&] { return dm_state()->params[9].raw == 10000 && button(*detail, "保存到 Flash").is_sensitive(); });
    CHECK(!timeout.get_parent()->has_css_class("canopy-param-dirty"));
    auto& master = widget<Gtk::Entry>(*detail, "MST_ID");
    master.set_text("0x21");
    click(*detail, "写入修改 (1)");
    wait([&] { return contains(*detail, "0x21"); });
    click(*detail, "取消");
    click(*detail, "放弃修改");
    click(*detail, "保存到 Flash");
    wait([&] { return contains(*detail, "已写入 Flash"); });
    screenshot(*detail, "detail_window_dark.png");
    click(*card("达妙 #1"), "详情");
    CHECK(wm.open_detail_count() == 1 && wm.find_device_detail(dm_id) == detail);
    theme(window, false);
    CHECK(detail->has_css_class("canopy-light") && !detail->has_css_class("canopy-dark"));
    click(*card("M3508"), "详情");
    auto* second = wm.find_device_detail(dji_id);
    CHECK(second && wm.open_detail_count() == 2);
    auto& panel = widget<DeviceDetailPanelBase>(*second);
    wait([&] { return panel.get_mapped() && widget<WaveformWidget>(*second).get_width() > 0; });
    check_header(*second);
    CHECK(widget<Gtk::SpinButton>(panel, "dji-min").is_sensitive());
    CHECK(widget<Gtk::SpinButton>(panel, "dji-max").is_sensitive());
    auto& gear = widget<Gtk::SpinButton>(panel, "dji-gear");
    gear.set_value(1);
    CHECK(gear.has_css_class("canopy-dirty"));
    click(panel, "应用机械参数");
    wait([&] { return dji_state()->mech.gear_ratio == 1 && !gear.has_css_class("canopy-dirty"); });
    click(panel, "出厂");
    click(panel, "应用机械参数");
    widget<Gtk::Expander>(panel).set_expanded(true);
    widget<Gtk::SpinButton>(panel, "dji-pos-kp").set_value(8);
    click(panel, "应用 PID");
    wait([&] { return dji_state()->full_tuning.pos.kp == 8; });
    click(panel, "恢复默认参数");
    wait([&] { return dji_state()->full_tuning.pos.kp == 6; });
    widget<Gtk::SpinButton>(panel, "dji-mit-limit").set_value(.75);
    click(panel, "应用 MIT 配置");
    wait([&] { return dji_state()->mit_config.torque_limit == .75; });
    screenshot(*second, "dji_detail_light.png");
    click(panel, "注入");
    wait([&] { return dji_state()->error == 8 && contains(panel, "0x08"); });
    click(panel, "清除");
    wait([&] { return !dji_state()->error; });
    click(*detail, "使能");
    wait([&] { return snap().motors.front().enabled && contains(*detail, "已使能"); });
    click(*detail, "急停");
    CHECK(snap().estop_count == 1 && !snap().motors.front().enabled);
    session->disconnect();
    wait([&] { return contains(*detail, "离线") && contains(*second, "离线"); });
    CHECK(wm.open_detail_count() == 2 && !button(*detail, "使能").is_sensitive());
    CHECK(session->connect(adapter) && session->unbind_device(dm_id));
    wait([&] { return wm.open_detail_count() == 1; });
    CHECK(!wm.find_device_detail(dm_id) && wm.find_device_detail(dji_id) == second);
    second->close();
    CHECK(wm.open_detail_count() == 0);
    settle();

    auto gm_id = session->bind_device("dji_rm", "GM6020 #1", DjiBindConfig{DjiModel::GM6020, 1});
    CHECK(gm_id);
    wait([&] { return card("GM6020 #1") && contains(*card("GM6020 #1"), "TX 0x1FE[0]"); });
    auto& gm_card = *card("GM6020 #1");
    auto& drive = widget<Gtk::Button>(gm_card, "dji-drive-switch");
    auto& gm_modes = widget<ModeSegmentedBar>(gm_card);
    auto& gm_units = widget<Gtk::DropDown>(gm_card);
    auto& gm_track = widget<DualTrackSlider>(gm_card);
    enter(widget<Gtk::Entry>(gm_track, "slider-bound-max"), "1.5");
    click(gm_card, "详情");
    auto* gm_detail = wm.find_device_detail(gm_id);
    CHECK(gm_detail);
    auto& gm_panel = widget<DeviceDetailPanelBase>(*gm_detail);
    wait([&] { return contains(gm_panel, "GM6020 · 电流环") && gm_panel.get_width() > 0; });
    check_header(*gm_detail);
    auto* velocity = find<Gtk::Expander>(gm_panel, [](auto& exp) {
        return exp.get_label() == "速度环 · Velocity";
    });
    CHECK(velocity);
    velocity->set_expanded(true);
    auto& limit = widget<Gtk::SpinButton>(gm_panel, "dji-limit");
    auto& output = widget<Gtk::SpinButton>(gm_panel, "dji-vel-output");
    auto& resistance = widget<Gtk::SpinButton>(gm_panel, "dji-r");
    auto check_drive = [&](bool volt) {
        wait([&] {
            return contains(gm_card, volt ? "TX 0x1FF[0]" : "TX 0x1FE[0]") &&
                   contains(gm_panel, volt ? "TX 0x1FF [0]" : "TX 0x1FE [0]") &&
                   contains(gm_panel, volt ? "GM6020 · 电压环" : "GM6020 · 电流环");
        });
        CHECK(wm.find_device_detail(gm_id) == gm_detail && card("GM6020 #1") == &gm_card);
        CHECK(drive.get_label() == (volt ? "电压环" : "电流环"));
        CHECK(button(gm_modes, volt ? "电压" : "电流").get_mapped());
        CHECK(contains(gm_card, volt ? "电压限幅 · raw" : "安全限流 · A"));
        auto units = std::dynamic_pointer_cast<Gtk::StringList>(gm_units.get_model());
        CHECK(units && gm_units.get_selected() == 0 && units->get_string(0) == (volt ? "raw" : "A") &&
              units->get_string(1) == (volt ? "V" : "N·m"));
        CHECK(resistance.get_parent()->get_visible() == volt);
        double max = volt ? 25000 : 3;
        CHECK(widget<Gtk::Scale>(gm_track).get_adjustment()->get_upper() == max);
        for (auto* f : {&limit, &output}) {
            CHECK(f->get_adjustment()->get_upper() == max && f->get_value() == max);
            CHECK(f->get_adjustment()->get_step_increment() == (volt ? 50 : .05));
            CHECK(f->get_digits() == (volt ? 0u : 2u) && !f->has_css_class("canopy-dirty"));
        }
    };
    limit.set_value(1);
    CHECK(limit.has_css_class("canopy-dirty"));
    click(gm_panel, "电压环 (0x1FF)");
    check_drive(true);
    screenshot(*gm_detail, "gm6020_voltage_light.png");
    click(drive);
    check_drive(false);
    CHECK(session->virtual_device(adapter)->set_dji_gm6020_mode(1, DjiDriveMode::Voltage));
    CHECK(session->set_device_enabled(gm_id, true));
    CHECK(session->send_device_command(gm_id, DjiCommand{DjiTarget{.5}}));
    wait([&] { return contains(gm_card, "GM6020 未响应") && contains(gm_panel, "GM6020 未响应"); });
    click(gm_panel, "切换至电压环");
    check_drive(true);
    CHECK(!contains(gm_card, "GM6020 未响应") && !contains(gm_panel, "GM6020 未响应"));
    click(gm_panel, "电流环 (0x1FE)");
    check_drive(false);
    gm_detail->close();
    CHECK(session->unbind_device(gm_id));

    CHECK(wm.open_device_detail(dji_id, snap()));
    auto factory = [] {
        return std::make_unique<Gtk::Window>();
    };
    auto* aux = wm.open_aux_window("plot", factory);
    CHECK(aux && wm.open_aux_window("plot", factory) == aux && wm.open_aux_count() == 1);
    click(add);
    window.close();
    CHECK(!modal.is_open() && wm.open_detail_count() == 0 && wm.open_aux_count() == 0);
    CHECK(snap().shutdown_complete);
    return 0;
}
TEST_END
