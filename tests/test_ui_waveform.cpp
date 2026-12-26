#include "canopy/ui/waveform_widget.h"
#include "gtk_test_helpers.h"
#include <giomm/listmodel.h>
#include <gtkmm/application.h>
#include <gtkmm/cssprovider.h>
#include <gtkmm/stylecontext.h>
#include <gtkmm/togglebutton.h>

using namespace canopy;
using namespace gtk_test;

namespace {
constexpr std::array<TelemetryChannelMeta, 3> channels{{
    {"pos", "位置", "rad", TelemetryGroup::Position},
    {"ref", "目标位置", "rad", TelemetryGroup::Position, 0x7AE3D3CC, true},
    {"vel", "速度", "rad/s", TelemetryGroup::Velocity, 0x60A5FAFF, false, false},
}};

void feed(TelemetryStream& stream, unsigned n, unsigned period_us = 1000) {
    double offset = stream.write_seq();
    for (unsigned i = 0; i < n; ++i) {
        TelemetrySample s{};
        s.timestamp_us = uint64_t(offset + i) * period_us;
        double phase = (offset + i) * .006;
        s.set(0, std::sin(phase));
        if (i % 5000 > 250)
            s.set(1, std::sin(phase + .2));
        if (i == 3456)
            s.values[1] = NAN; // Even with a valid mask, start a new subpath.
        s.set(2, 6 * std::cos(phase));
        stream.push(s);
    }
}

template <class F> void controller(Gtk::Widget& canvas, GType type, F emit) {
    auto list = canvas.observe_controllers();
    for (unsigned i = 0; i < list->get_n_items(); ++i) {
        auto item = list->get_object(i);
        if (G_TYPE_CHECK_INSTANCE_TYPE(item->gobj(), type)) {
            emit(item->gobj());
            return;
        }
    }
    throw std::runtime_error("Missing waveform controller");
}

void collect_strokes(GskRenderNode* node, std::vector<GskRenderNode*>& strokes) {
    switch (gsk_render_node_get_node_type(node)) {
    case GSK_CONTAINER_NODE:
        for (guint i = 0; i < gsk_container_node_get_n_children(node); ++i)
            collect_strokes(gsk_container_node_get_child(node, i), strokes);
        break;
    case GSK_TRANSFORM_NODE:
        collect_strokes(gsk_transform_node_get_child(node), strokes);
        break;
    case GSK_CLIP_NODE:
        collect_strokes(gsk_clip_node_get_child(node), strokes);
        break;
    case GSK_DEBUG_NODE:
        collect_strokes(gsk_debug_node_get_child(node), strokes);
        break;
    case GSK_STROKE_NODE:
        strokes.push_back(node);
        break;
    case GSK_CAIRO_NODE:
        throw std::runtime_error("Unexpected Cairo node in waveform canvas");
    default:
        break;
    }
}

// Check the submitted scene, not just the decimator's intermediate data.
void check_paths(Gtk::Widget& canvas) {
    gtk_test_widget_wait_for_draw(canvas.gobj());
    auto* snapshot = gtk_snapshot_new();
    gtk_widget_snapshot_child(canvas.get_parent()->gobj(), canvas.gobj(), snapshot);
    std::unique_ptr<GskRenderNode, decltype(&gsk_render_node_unref)> root(
        gtk_snapshot_free_to_node(snapshot), gsk_render_node_unref);
    CHECK(root);
    std::vector<GskRenderNode*> strokes;
    collect_strokes(root.get(), strokes);
    CHECK(strokes.size() == 2);
    for (size_t i = 0; i < strokes.size(); ++i) {
        auto* stroke = gsk_stroke_node_get_stroke(strokes[i]);
        CHECK(gsk_stroke_get_line_cap(stroke) == GSK_LINE_CAP_ROUND);
        CHECK(gsk_stroke_get_line_join(stroke) == GSK_LINE_JOIN_ROUND);
        gsize n;
        auto* dash = gsk_stroke_get_dash(stroke, &n);
        CHECK(i == 0 ? n == 0 : n == 2 && dash[0] == 6 && dash[1] == 4);
        struct Counts {
            int points{}, moves{}, column{-1}, in_column{}, peak{};
        } counts;
        gsk_path_foreach(
            gsk_stroke_node_get_path(strokes[i]), GSK_PATH_FOREACH_ALLOW_ONLY_LINES,
            [](GskPathOperation op, const graphene_point_t* pts, gsize len, float,
               gpointer data) -> gboolean {
                auto& c = *static_cast<Counts*>(data);
                int column = int(pts[len - 1].x);
                c.in_column = column == c.column ? c.in_column + 1 : 1;
                c.column = column;
                c.peak = std::max(c.peak, c.in_column);
                ++c.points;
                c.moves += op == GSK_PATH_MOVE;
                return true;
            },
            &counts);
        CHECK(counts.points > 100 && counts.points <= 2 * canvas.get_width());
        CHECK(counts.peak <= 2);
        CHECK(counts.moves == (i == 0 ? 1 : 3)); // NaN and missing-mask interval in reference.
    }
}
} // namespace

int main() try {
    if (!gtk_init_check())
        return 77;
    auto app = Gtk::Application::create("org.wispcan.canopy.waveform", Gio::Application::Flags::NON_UNIQUE);
    CHECK(app->register_application());
    Gtk::Window window;
    app->add_window(window);
    window.set_default_size(600, 580);
    auto css = Gtk::CssProvider::create();
    css->load_from_resource("/org/wispcan/canopy/style.css");
    Gtk::StyleContext::add_provider_for_display(window.get_display(), css,
                                                GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    window.add_css_class("canopy");
    window.add_css_class("canopy-light");
    auto stream = std::make_shared<TelemetryStream>(channels);
    ui::WaveformWidget wave(stream);
    window.set_child(wave);
    window.present();
    CHECK(wave.stacked_lanes() && wave.time_window_s() == 5 && !wave.paused());
    auto& canvas = widget<Gtk::Widget>(wave, "waveform-canvas");
    wave.set_time_window_s(1);
    feed(*stream, 10000, 100);
    wait([&] { return contains(wave, "10000 Hz · GSK"); });
    const char* force = std::getenv("CANOPY_WAVEFORM_SOFTWARE");
    bool native =
        std::string_view(G_OBJECT_TYPE_NAME(window.get_display()->gobj())) != "GdkBroadwayDisplay";
    CHECK(wave.is_gpu_active() == (native && !(force && std::string_view(force) == "1")));
    check_paths(canvas);

    window.set_size_request(1040, 580);
    stream = std::make_shared<TelemetryStream>(channels);
    wave.set_stream(stream);
    wave.set_time_window_s(5);
    feed(*stream, 32000);
    wait([&] { return contains(wave, "1000 Hz"); });
    CHECK(!wave.channel_visible(2));
    wave.set_channel_visible(2, true);
    auto* pill =
        find<Gtk::ToggleButton>(wave, [](auto& b) { return b.has_css_class("canopy-waveform-pill"); });
    CHECK(pill);
    click(*pill);
    CHECK(!wave.channel_visible(0));
    click(*pill);
    CHECK(wave.channel_visible(0) && wave.channel_visible(2));
    click(wave, "暂停");
    CHECK(wave.paused());
    feed(*stream, 34000);
    gboolean handled = false;
    controller(canvas, GTK_TYPE_EVENT_CONTROLLER_SCROLL,
               [&](auto* c) { g_signal_emit_by_name(c, "scroll", 0., -1., &handled); });
    CHECK(handled && wave.time_window_s() == 4);
    auto* value = find<Gtk::Label>(*pill, [](auto& l) { return l.has_css_class("canopy-mono"); });
    CHECK(value);
    auto tail = value->get_text();
    controller(canvas, GTK_TYPE_GESTURE_DRAG, [](auto* c) {
        g_signal_emit_by_name(c, "drag-begin", 100., 100.);
        g_signal_emit_by_name(c, "drag-update", 200., 0.);
    });
    wait([&] { return value->get_text() != tail; });
    for (int seconds : {2, 5, 10, 30}) {
        click(wave, (std::to_string(seconds) + "s").c_str());
        CHECK(wave.time_window_s() == seconds);
        settle(35ms);
    }
    screenshot(window, "waveform_light.png");
    click(wave, "分栏");
    CHECK(!wave.stacked_lanes());
    window.remove_css_class("canopy-light");
    window.add_css_class("canopy-dark");
    wave.set_time_window_s(.1);
    CHECK(wave.time_window_s() == .5);
    settle();
    controller(canvas, GTK_TYPE_EVENT_CONTROLLER_MOTION,
               [](auto* c) { g_signal_emit_by_name(c, "motion", 400., 150.); });
    settle();
    screenshot(window, "waveform_dark.png");
    click(wave, "自动缩放");
    controller(canvas, GTK_TYPE_GESTURE_CLICK,
               [](auto* c) { g_signal_emit_by_name(c, "pressed", 2, 400., 150.); });
    CHECK(!wave.paused() && wave.time_window_s() == 5);
    CHECK(dynamic_cast<Gtk::ToggleButton&>(button(wave, "自动缩放")).get_active());
    wave.set_paused(true);
    click(wave, "清空");
    CHECK(stream->write_seq() == 66000);
    click(wave, "继续");
    CHECK(!wave.paused());
    wait([&] { return contains(wave, "0 Hz ·") && !contains(wave, "1000 Hz"); });
    feed(*stream, 1200);
    wait([&] { return contains(wave, "1000 Hz"); });
    std::weak_ptr<TelemetryStream> retained = stream;
    stream.reset();
    CHECK(!retained.expired());
    wave.set_stream(nullptr);
    CHECK(retained.expired() && !wave.channel_visible(0));
    settle();
    stream = std::make_shared<TelemetryStream>(std::span(channels).first(1));
    wave.set_stream(stream);
    feed(*stream, 500);
    wait([&] { return contains(wave, "1000 Hz"); });
    CHECK(wave.channel_visible(0) && !wave.channel_visible(1));
    retained = stream;
    stream.reset();
    wave.on_window_closing();
    CHECK(retained.expired() && !wave.is_gpu_active());
    window.close();
    settle();
    return 0;
}
TEST_END
