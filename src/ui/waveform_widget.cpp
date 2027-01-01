#include "canopy/ui/waveform_widget.h"
#include "waveform_decimator.h"

#include <gtk/gtk.h>
#include <glibmm/markup.h>
#include <gtkmm/button.h>
#include <gtkmm/eventcontrollerkey.h>
#include <gtkmm/eventcontrollermotion.h>
#include <gtkmm/eventcontrollerscroll.h>
#include <gtkmm/flowbox.h>
#include <gtkmm/gestureclick.h>
#include <gtkmm/gesturedrag.h>
#include <gtkmm/label.h>
#include <gtkmm/snapshot.h>
#include <gtkmm/togglebutton.h>
#include <gdkmm/frameclock.h>
#include <cstdlib>
#include <format>

namespace canopy::ui {
namespace {
using Snapshot = Glib::RefPtr<Gtk::Snapshot>;
struct Rect {
    graphene_rect_t raw{};
    Rect() { graphene_rect_init(&raw, 0, 0, 0, 0); }
    Rect(float x, float y, float w, float h) { graphene_rect_init(&raw, x, y, w, h); }
    const graphene_rect_t* gobj() const { return &raw; }
};
using Samples = std::span<const TelemetrySample>;
constexpr float gutter = 58, footer = 24, gap = 8;
constexpr std::array presets{2, 5, 10, 30};

struct Color {
    float r, g, b, a;
    constexpr Color(uint32_t rgba)
        : r((rgba >> 24) / 255.f), g(((rgba >> 16) & 255) / 255.f), b(((rgba >> 8) & 255) / 255.f),
          a((rgba & 255) / 255.f) {}
    Gdk::RGBA rgba() const { return {r, g, b, a}; }
};

struct Palette {
    Color background, grid, divider, text, cursor, card, border;
};
constexpr Palette dark{0x15181cff, 0x272e36ff, 0x46515eff, 0xafbbc6ff, 0xe8edf273, 0x181b1fe6, 0x38414bff};
constexpr Palette light{0xffffffff, 0xe6ececff, 0xbcc7cbff, 0x56646cff, 0x20292d66, 0xffffffef, 0xdce2e2ff};

struct Curve {
    TelemetryChannelMeta meta;
    PlotScale scale{};
    std::unique_ptr<GskPath, decltype(&gsk_path_unref)> path{nullptr, gsk_path_unref};
    bool visible{};
    size_t group_id{};
    float stroke() const {
        return meta.dashed ? 1.5f : meta.group == TelemetryGroup::Temperature ? 1.8f : 2.f;
    }
};

// The decimator passes sparse data through and splits buckets at gaps. Fold
// those runs back into one pair of extrema per column without joining runs.
GskPath* curve_path(std::span<const PlotVertex> vertices, const PlotScale& scale) {
    if (vertices.empty())
        return nullptr;
    auto* builder = gsk_path_builder_new();
    struct Point {
        const PlotVertex* vertex{};
        size_t run{};
    };
    size_t run = 1, previous = 0;
    auto emit = [&](Point p) {
        auto& v = *p.vertex;
        if (p.run == previous)
            gsk_path_builder_line_to(builder, v.x_px, v.y_px);
        else
            gsk_path_builder_move_to(builder, v.x_px, v.y_px);
        previous = p.run;
    };
    Point lo, hi;
    auto flush = [&] {
        if (!lo.vertex)
            return;
        if (hi.vertex < lo.vertex)
            std::swap(lo, hi);
        emit(lo);
        if (lo.vertex != hi.vertex)
            emit(hi);
    };
    int column = -1;
    for (const auto& v : vertices) {
        if (!std::isfinite(v.y_px)) {
            ++run;
            continue;
        }
        const int x = std::clamp(int(v.x_px - scale.x), 0, int(scale.width) - 1);
        if (x != column) {
            flush();
            column = x;
            lo = hi = {&v, run};
        } else {
            if (v.y_px < lo.vertex->y_px)
                lo = {&v, run};
            if (v.y_px >= hi.vertex->y_px)
                hi = {&v, run};
        }
    }
    flush();
    return gsk_path_builder_free_to_path(builder);
}

struct GridLine {
    Rect bounds;
    Color color;
};
struct Tick {
    float x, y;
    std::string label;
    bool centered;
};

struct Frame {
    Palette palette = light;
    std::array<Curve, kMaxTelemetryChannels> curves;
    std::vector<GridLine> grid;
    std::vector<Tick> ticks;
    Samples samples;
    size_t count{};
    float width{}, height{}, scale{1};
    double end{}, duration{5e6};
    float plot_width() const { return width - gutter - 10; }
    float bottom() const { return height - footer; }
    void line(float x1, float y1, float x2, float y2, bool strong = false) {
        const float px = 1 / scale;
        const bool vertical = x1 == x2;
        Rect bounds(vertical ? std::floor(x1 * scale) / scale : x1,
                    vertical ? y1 : std::floor(y1 * scale) / scale, vertical ? px : x2 - x1,
                    vertical ? y2 - y1 : px);
        grid.push_back({bounds, strong ? palette.divider : palette.grid});
    }
    Frame() {
        grid.reserve(128);
        ticks.reserve(128);
    }
};

std::string measurement(const TelemetrySample* sample, size_t i, const TelemetryChannelMeta& meta) {
    if (sample && sample->has(i) && std::isfinite(sample->values[i]))
        return std::format("{:+.3f} {}", sample->values[i], meta.unit);
    return std::format("— {}", meta.unit);
}

class WaveformCanvas final : public Gtk::Widget {
    const Frame& frame;
    double cursor{-1};

public:
    explicit WaveformCanvas(const Frame& f) : Glib::ObjectBase("CanopyWaveformCanvas"), frame(f) {
        set_name("waveform-canvas");
        set_size_request(240, 220);
        set_focusable(true);
        set_hexpand(true);
        set_vexpand(true);
        auto motion = Gtk::EventControllerMotion::create();
        motion->signal_motion().connect([this](double x, double y) {
            cursor = y <= frame.bottom() ? x : -1;
            queue_draw();
        });
        motion->signal_leave().connect([this] {
            cursor = -1;
            queue_draw();
        });
        add_controller(motion);
    }

private:
    static void append_color(const Snapshot& snapshot, Color ink, const Rect& bounds) {
        auto rgba = ink.rgba();
        gtk_snapshot_append_color(snapshot->gobj(), rgba.gobj(), bounds.gobj());
    }

    static void stroke_curve(const Snapshot& snapshot, const Curve& curve) {
        const auto& s = curve.scale;
        Rect clip(s.x, s.top, s.width, s.height);
        gtk_snapshot_push_clip(snapshot->gobj(), clip.gobj());
        auto* stroke = gsk_stroke_new(curve.stroke());
        gsk_stroke_set_line_join(stroke, GSK_LINE_JOIN_ROUND);
        gsk_stroke_set_line_cap(stroke, GSK_LINE_CAP_ROUND);
        if (curve.meta.dashed) {
            constexpr float dash[] = {6, 4};
            gsk_stroke_set_dash(stroke, dash, 2);
        }
        auto rgba = Color(curve.meta.color_rgba).rgba();
        gtk_snapshot_append_stroke(snapshot->gobj(), curve.path.get(), stroke, rgba.gobj());
        gsk_stroke_free(stroke);
        snapshot->pop();
    }

    static void rounded_box(const Snapshot& snapshot, const Rect& bounds, float radius, Color ink) {
        // The gtkmm rounded clip wrapper requires 4.20; Canopy supports 4.10+.
        GskRoundedRect clip;
        gsk_rounded_rect_init_from_rect(&clip, bounds.gobj(), radius);
        gtk_snapshot_push_rounded_clip(snapshot->gobj(), &clip);
        append_color(snapshot, ink, bounds);
        snapshot->pop();
    }

    void snapshot_vfunc(const Snapshot& snapshot) override {
        auto& palette = frame.palette;
        append_color(snapshot, palette.background, Rect(0, 0, float(get_width()), float(get_height())));
        for (const auto& line : frame.grid)
            append_color(snapshot, line.color, line.bounds);
        for (const auto& curve : frame.curves)
            if (curve.path)
                stroke_curve(snapshot, curve);

        auto layout = create_pango_layout("");
        auto font = layout->get_context()->get_font_description();
        font.set_absolute_size(11 * PANGO_SCALE);
        layout->set_font_description(font);
        auto text = [&](std::string_view str, float x, float y, Color ink, float anchor = 0) {
            layout->set_text(std::string(str));
            int w, h;
            layout->get_pixel_size(w, h);
            snapshot->save();
            graphene_point_t origin{};
            graphene_point_init(&origin, std::round(x - w * anchor), std::round(y - h * .5f));
            gtk_snapshot_translate(snapshot->gobj(), &origin);
            snapshot->append_layout(layout, ink.rgba());
            snapshot->restore();
        };
        for (auto& tick : frame.ticks)
            text(tick.label, tick.x, tick.y, palette.text, tick.centered ? .5f : 1.f);
        if (frame.samples.empty() || cursor < gutter || cursor > gutter + frame.plot_width())
            return;
        double t = frame.end - frame.duration * (1 - (cursor - gutter) / frame.plot_width());
        auto it = std::ranges::lower_bound(frame.samples, t, {}, &TelemetrySample::timestamp_us);
        if (it == frame.samples.end() ||
            (it != frame.samples.begin() && t - (it - 1)->timestamp_us < it->timestamp_us - t))
            --it;
        float x = gutter + frame.plot_width() * (1 - (frame.end - it->timestamp_us) / frame.duration);
        append_color(snapshot, palette.cursor,
                     Rect(std::floor(x * frame.scale) / frame.scale, 0, 1 / frame.scale, frame.bottom()));
        std::array<std::string, kMaxTelemetryChannels> rows;
        int width = 106, lines = 1;
        for (size_t i = 0; i < frame.count; ++i) {
            auto& c = frame.curves[i];
            if (!c.visible)
                continue;
            if (it->has(i)) {
                float y = c.scale.py(it->values[i]);
                if (y >= c.scale.top && y <= c.scale.top + c.scale.height)
                    rounded_box(snapshot, Rect(x - 3.5f, y - 3.5f, 7, 7), 3.5f, c.meta.color_rgba);
            }
            rows[i] = std::format("{}   {}", c.meta.label, measurement(&*it, i, c.meta));
            layout->set_text(rows[i]);
            int w, h;
            layout->get_pixel_size(w, h);
            width = std::max(width, w + 34);
            ++lines;
        }
        float left = x + 14 + width < frame.width ? x + 14 : std::max(2.f, x - 14 - width);
        float y = 14;
        rounded_box(snapshot, Rect(left - 1, y - 1, width + 2, lines * 19 + 12), 7, palette.border);
        rounded_box(snapshot, Rect(left, y, width, lines * 19 + 10), 6, palette.card);
        y += 14;
        text(std::format("Δt  {:.3f} s", (it->timestamp_us - frame.end) / 1e6), left + 10, y, palette.text);
        for (size_t i = 0; i < frame.count; ++i) {
            if (rows[i].empty())
                continue;
            y += 19;
            append_color(snapshot, Color(frame.curves[i].meta.color_rgba), Rect(left + 10, y - 1, 9, 3));
            text(rows[i], left + 24, y, palette.text);
        }
    }
};

struct Range {
    double low{}, high{};
    bool update(double min, double max, TelemetryGroup group, bool automatic) {
        if (!automatic && high > low)
            return false;
        constexpr std::array spans{.2, .5, .2, .5, 1., 5., 1.};
        if (min > max) {
            if (high > low)
                return false;
            min = max = 0;
        }
        const double center = (max + min) / 2;
        // Retain a representable interval even for very large, flat float signals.
        const double span = std::max({spans[size_t(group)], max - min, std::abs(center) * 1e-6});
        const double bottom = center - .6 * span, top = center + .6 * span;
        const bool reset = high <= low;
        low = reset || bottom <= low || bottom - low < .001 * span ? bottom : std::lerp(low, bottom, .08);
        high = reset || top >= high || high - top < .001 * span ? top : std::lerp(high, top, .08);
        return low != bottom || high != top;
    }
};

bool same_lane(const TelemetryChannelMeta& a, const TelemetryChannelMeta& b) {
    return a.group == b.group && (a.group != TelemetryGroup::Other || a.unit == b.unit);
}

void axes(Frame& f, const PlotScale& s, std::string_view unit, bool percent) {
    double step = nice_step((s.high - s.low) / std::max(1., s.height / 38));
    int digits = std::clamp(int(-std::floor(std::log10(step))), 0, 6);
    f.line(gutter, s.top + s.height, gutter + s.width, s.top + s.height, true);
    if (s.height >= 20 && !percent)
        f.ticks.push_back({gutter - 8, float(s.top + 8), std::string(unit), false});
    for (double tick = std::ceil(s.low / step); tick <= s.high / step + 1e-6; ++tick) {
        double v = tick == 0 ? 0 : tick * step;
        auto y = s.py(v);
        f.line(gutter, y, gutter + s.width, y, std::abs(v) < step * 1e-6);
        if (!percent && (y < s.top + 23 || y > s.top + s.height - 5))
            continue;
        auto label = percent ? std::format("{:.0f}%", v * 100) : std::format("{:.{}f}", v, digits);
        if (label.size() > 7)
            label = std::format("{:.2g}", v);
        f.ticks.push_back({gutter - 8, y, std::move(label), false});
    }
}

void time_axis(Frame& f) {
    double seconds = f.duration / 1e6;
    double step = nice_step(seconds / std::max(1.f, f.plot_width() / 90));
    for (int i = 0; i * step <= seconds + 1e-7; ++i) {
        float x = gutter + f.plot_width() * (1 - i * step / seconds);
        f.line(x, 4, x, f.bottom());
        auto label = i ? std::format("−{:.{}f}s", i * step, step < .1 ? 2 : 1) : "0s";
        f.ticks.push_back({x, f.bottom() + 12, std::move(label), true});
    }
}

} // namespace

struct WaveformWidget::Impl {
    WaveformWidget& owner;
    std::shared_ptr<const TelemetryStream> stream;
    std::vector<TelemetrySample> scratch = std::vector<TelemetrySample>(kTelemetryRingCapacity);
    Samples history;
    Frame frame;
    std::array<Range, kMaxTelemetryChannels> ranges{};
    std::vector<size_t> active_groups;
    Gtk::Box toolbar{Gtk::Orientation::HORIZONTAL, 6}, modes;
    std::array<Gtk::ToggleButton, presets.size()> buttons;
    Gtk::ToggleButton lanes{"分栏"}, automatic{"自动缩放"}, pause{"暂停"};
    Gtk::Button clear{"清空"};
    Gtk::Label badge;
    Gtk::FlowBox legend;
    std::array<Gtk::ToggleButton*, kMaxTelemetryChannels> pills{};
    std::array<Gtk::Label*, kMaxTelemetryChannels> labels{};
    WaveformCanvas canvas{frame};
    std::vector<PlotVertex> vertices;
    std::vector<sigc::connection> themes;
    sigc::connection map, unmap;
    unsigned tick{};
    uint64_t floor{}, seq{}, epoch{};
    gint64 last_draw{}, last_labels{};
    double rate{}, drag_origin{};
    bool gpu{}, dirty{true}, animating{}, closed{}, updating{};

    explicit Impl(WaveformWidget& w) : owner(w) {
        owner.add_css_class("canopy-waveform");
        toolbar.add_css_class("canopy-waveform-toolbar");
        modes.add_css_class("canopy-modes");
        toolbar.append(modes);
        for (size_t i = 0; i < presets.size(); ++i) {
            auto& b = buttons[i];
            b.set_label(std::format("{}s", presets[i]));
            if (i)
                b.set_group(buttons.front());
            b.set_active(presets[i] == 5);
            b.signal_toggled().connect([this, i] {
                if (!updating && buttons[i].get_active())
                    owner.set_time_window_s(presets[i]);
            });
            modes.append(b);
        }
        lanes.set_active(true);
        lanes.signal_toggled().connect([this] {
            lanes.set_label(lanes.get_active() ? "分栏" : "叠加");
            dirty = true;
        });
        lanes.set_tooltip_text("切换分栏 / 叠加显示");
        automatic.set_active(true);
        automatic.set_tooltip_text("自动调整或锁定纵轴范围 · 双击图表重置缩放");
        automatic.signal_toggled().connect([this] {
            if (automatic.get_active())
                ranges = {};
            dirty = true;
        });
        badge.add_css_class("canopy-muted");
        badge.add_css_class("canopy-mono");
        badge.set_hexpand(true);
        badge.set_halign(Gtk::Align::END);
        pause.signal_toggled().connect([this] {
            pause.set_label(pause.get_active() ? "继续" : "暂停");
            if (pause.get_active())
                read(true);
            dirty = true;
        });
        clear.signal_clicked().connect([this] { owner.clear_view(); });
        toolbar.append(lanes);
        toolbar.append(automatic);
        toolbar.append(badge);
        toolbar.append(pause);
        toolbar.append(clear);
        owner.append(toolbar);
        owner.append(canvas);
        vertices.reserve(kTelemetryRingCapacity * 2);
        legend.set_selection_mode(Gtk::SelectionMode::NONE);
        legend.set_min_children_per_line(1);
        legend.set_max_children_per_line(kMaxTelemetryChannels);
        legend.add_css_class("canopy-waveform-legend");
        owner.append(legend);
        gestures();
        map = owner.signal_map().connect([this] { start(); });
        unmap = owner.signal_unmap().connect([this] { stop(); });
    }

    void gestures() {
        auto keys = Gtk::EventControllerKey::create();
        keys->signal_key_pressed().connect(
            [this](guint key, guint, Gdk::ModifierType) {
                if (key != GDK_KEY_space)
                    return false;
                owner.set_paused(!owner.paused());
                return true;
            },
            false);
        canvas.add_controller(keys);
        auto click = Gtk::GestureClick::create();
        click->signal_pressed().connect([this](int n, double, double) {
            canvas.grab_focus();
            if (n == 2) {
                ranges = {};
                automatic.set_active(true);
                owner.set_time_window_s(5);
                owner.set_paused(false);
            }
        });
        canvas.add_controller(click);
        auto scroll = Gtk::EventControllerScroll::create();
        scroll->set_flags(Gtk::EventControllerScroll::Flags::VERTICAL);
        scroll->signal_scroll().connect(
            [this](double, double dy) {
                if (dy)
                    owner.set_time_window_s(owner.time_window_s() * (dy > 0 ? 1.25 : .8));
                return true;
            },
            false);
        canvas.add_controller(scroll);
        auto drag = Gtk::GestureDrag::create();
        drag->signal_drag_begin().connect([this](double, double) { drag_origin = frame.end; });
        drag->signal_drag_update().connect([this](double dx, double) {
            if (owner.paused() && !history.empty() && frame.plot_width() > 0) {
                frame.end = drag_origin - dx * frame.duration / frame.plot_width();
                dirty = true;
            }
        });
        canvas.add_controller(drag);
    }

    void theme() {
        for (Gtk::Widget* w = &owner; w; w = w->get_parent()) {
            if (w->has_css_class("canopy-dark") || w->has_css_class("canopy-light")) {
                frame.palette = w->has_css_class("canopy-dark") ? dark : light;
                dirty = true;
                break;
            }
        }
    }
    void start() {
        if (closed || tick)
            return;
        for (Gtk::Widget* w = &owner; w; w = w->get_parent())
            themes.push_back(w->property_css_classes().signal_changed().connect([this] { theme(); }));
        theme();
        const char* force = std::getenv("CANOPY_WAVEFORM_SOFTWARE");
        auto display = owner.get_display();
        gpu = display && !(force && std::string_view(force) == "1") &&
              std::string_view(G_OBJECT_TYPE_NAME(display->gobj())) != "GdkBroadwayDisplay";
        dirty = true;
        last_labels = 0;
        tick = owner.add_tick_callback([this](const Glib::RefPtr<Gdk::FrameClock>& clock) {
            update(clock->get_frame_time());
            return true;
        });
    }
    void stop() {
        if (tick) {
            owner.remove_tick_callback(tick);
            tick = 0;
        }
        for (auto& c : themes)
            c.disconnect();
        themes.clear();
        gpu = false;
    }
    void reset_data() {
        frame.samples = history = {};
        for (auto& c : frame.curves)
            c.path.reset();
        frame.end = rate = 0;
        ranges = {};
        last_labels = 0;
        dirty = true;
    }
    void bind(std::shared_ptr<const TelemetryStream> next) {
        reset_data();
        floor = seq = epoch = 0;
        stream = std::move(next);
        while (auto* child = legend.get_first_child())
            legend.remove(*child);
        pills = {};
        labels = {};
        frame.count = stream ? stream->channel_count() : 0;
        active_groups.reserve(frame.count);
        for (size_t i = 0; i < frame.count; ++i) {
            auto& c = frame.curves[i];
            c.meta = stream->channels()[i];
            c.visible = c.meta.default_visible;
            // Keep range identity stable when the first channel in a group is hidden.
            c.group_id = 0;
            while (c.group_id < i && !same_lane(c.meta, frame.curves[c.group_id].meta))
                ++c.group_id;
            auto* pill = Gtk::make_managed<Gtk::ToggleButton>();
            auto* row = Gtk::make_managed<Gtk::Box>(Gtk::Orientation::HORIZONTAL, 6);
            auto* title = Gtk::make_managed<Gtk::Label>();
            title->set_markup(std::format("<span foreground=\"#{:06x}\">{}</span>  {}",
                                          c.meta.color_rgba >> 8, c.meta.dashed ? "– –" : "━━",
                                          Glib::Markup::escape_text(std::string(c.meta.label)).raw()));
            auto* value = Gtk::make_managed<Gtk::Label>();
            value->add_css_class("canopy-mono");
            value->set_width_chars(10);
            row->append(*title);
            row->append(*value);
            pill->set_child(*row);
            pill->add_css_class("canopy-waveform-pill");
            pill->set_active(c.visible);
            pill->signal_toggled().connect([this, i, pill] {
                frame.curves[i].visible = pill->get_active();
                regroup();
            });
            legend.append(*pill);
            pills[i] = pill;
            labels[i] = value;
        }
        regroup();
        if (owner.paused())
            read(true);
        refresh_labels();
    }
    void read(bool freeze) {
        if (!stream)
            return;
        // Sample the counters before the copy: a racing publication will
        // request another frame. Pause retains the whole history for panning.
        epoch = stream->epoch();
        seq = stream->write_seq();
        size_t n =
            stream->read_window_since(floor, freeze ? UINT64_MAX : uint64_t(frame.duration), scratch);
        history = Samples(scratch).first(n);
        frame.end = n ? history.back().timestamp_us : 0;
        if (n > 1 && frame.end > history.front().timestamp_us) {
            double hz = (n - 1) * 1e6 / (frame.end - history.front().timestamp_us);
            rate = rate ? std::lerp(rate, hz, .15) : hz;
        } else {
            rate = 0;
        }
    }
    void refresh_labels() {
        badge.set_text(std::format("{:.0f} Hz · GSK", rate));
        for (size_t i = 0; i < frame.count; ++i)
            labels[i]->set_text(measurement(frame.samples.empty() ? nullptr : &frame.samples.back(), i,
                                            frame.curves[i].meta));
    }
    void select_window() {
        frame.samples = history;
        if (!owner.paused() || history.empty())
            return;
        double tail = history.back().timestamp_us;
        frame.end =
            std::clamp(frame.end, std::min(tail, history.front().timestamp_us + frame.duration), tail);
        auto first = std::ranges::lower_bound(history, frame.end - frame.duration, {},
                                              &TelemetrySample::timestamp_us);
        auto end = std::ranges::upper_bound(history, frame.end, {}, &TelemetrySample::timestamp_us);
        frame.samples = {first, end};
    }

    void regroup() {
        active_groups.clear();
        for (size_t i = 0; i < frame.count; ++i) {
            const auto& c = frame.curves[i];
            if (c.visible && std::ranges::find(active_groups, c.group_id) == active_groups.end())
                active_groups.push_back(c.group_id);
        }
        std::ranges::sort(active_groups, [this](size_t a, size_t b) {
            auto x = frame.curves[a].meta.group, y = frame.curves[b].meta.group;
            return x == y ? a < b : x < y;
        });
        dirty = true;
    }
    void geometry() {
        auto& f = frame;
        f.grid.clear();
        f.ticks.clear();
        animating = false;
        time_axis(f);
        for (auto& c : f.curves)
            c.path.reset();
        const size_t count = active_groups.size();
        if (!count)
            return;
        bool percent = !owner.stacked_lanes() && count > 1;
        float h = (f.bottom() - gap) / (percent ? 1 : count) - gap;
        for (size_t lane = 0; lane < count; ++lane) {
            auto id = active_groups[lane];
            auto& meta = f.curves[id].meta;
            double min = INFINITY, max = -INFINITY;
            for (size_t i = 0; i < f.count; ++i) {
                if (!f.curves[i].visible || f.curves[i].group_id != id)
                    continue;
                for (auto& s : f.samples) {
                    if (s.has(i) && std::isfinite(s.values[i])) {
                        min = std::min(min, double(s.values[i]));
                        max = std::max(max, double(s.values[i]));
                    }
                }
            }
            auto& r = ranges[id];
            animating |= r.update(min, max, meta.group, automatic.get_active());
            float top = gap + (percent ? 0 : lane) * (h + gap);
            PlotScale scale{f.end - f.duration, f.end, gutter, f.plot_width(), top, h, r.low, r.high};
            for (size_t i = 0; i < f.count; ++i) {
                auto& c = f.curves[i];
                if (!c.visible || f.curves[i].group_id != id)
                    continue;
                c.scale = scale;
                decimate_channel(f.samples, i, scale, vertices);
                c.path.reset(curve_path(vertices, scale));
            }
            if (percent) {
                if (lane)
                    continue;
                scale.low = 0;
                scale.high = 1;
            }
            axes(f, scale, meta.unit, percent);
        }
    }
    void update(gint64 now) {
        if (now - last_draw < 15000)
            return;
        int w = canvas.get_width(), h = canvas.get_height(), scale = canvas.get_scale_factor();
        if (w < 100 || h < 120)
            return;
        dirty |= frame.width != w || frame.height != h || frame.scale != scale;
        bool changed =
            !owner.paused() && stream && (stream->write_seq() != seq || stream->epoch() != epoch);
        if (!dirty && !changed && !animating) {
            if (last_labels < last_draw && now - last_labels >= 66000) {
                refresh_labels();
                last_labels = now;
            }
            return;
        }
        frame.width = w;
        frame.height = h;
        frame.scale = scale;
        last_draw = now;
        if (!owner.paused() && (changed || dirty))
            read(false);
        select_window();
        geometry();
        if (dirty || now - last_labels >= 66000) {
            refresh_labels();
            last_labels = now;
        }
        dirty = false;
        canvas.queue_draw();
    }
};

WaveformWidget::WaveformWidget(std::shared_ptr<const TelemetryStream> stream)
    : Glib::ObjectBase("CanopyWaveform"), Gtk::Box(Gtk::Orientation::VERTICAL),
      impl_(std::make_unique<Impl>(*this)) {
    set_stream(std::move(stream));
}
WaveformWidget::~WaveformWidget() { on_window_closing(); }
void WaveformWidget::set_stream(std::shared_ptr<const TelemetryStream> stream) {
    if (!impl_->closed && impl_->stream != stream)
        impl_->bind(std::move(stream));
}
void WaveformWidget::set_paused(bool paused) { impl_->pause.set_active(paused); }
bool WaveformWidget::paused() const noexcept { return impl_->pause.get_active(); }
void WaveformWidget::set_time_window_s(double seconds) {
    if (!std::isfinite(seconds))
        return;
    auto& p = *impl_;
    seconds = std::clamp(seconds, .5, 30.);
    p.frame.duration = seconds * 1e6;
    p.updating = true;
    for (size_t i = 0; i < presets.size(); ++i)
        p.buttons[i].set_active(seconds == presets[i]);
    p.updating = false;
    p.dirty = true;
}
double WaveformWidget::time_window_s() const noexcept { return impl_->frame.duration / 1e6; }
void WaveformWidget::set_stacked_lanes(bool stacked) { impl_->lanes.set_active(stacked); }
bool WaveformWidget::stacked_lanes() const noexcept { return impl_->lanes.get_active(); }
void WaveformWidget::set_channel_visible(size_t i, bool visible) {
    if (i < impl_->frame.count)
        impl_->pills[i]->set_active(visible);
}
bool WaveformWidget::channel_visible(size_t i) const noexcept {
    return i < impl_->frame.count && impl_->frame.curves[i].visible;
}
void WaveformWidget::clear_view() {
    auto& p = *impl_;
    p.floor = p.stream ? p.stream->write_seq() : 0;
    p.reset_data();
}
void WaveformWidget::on_window_closing() {
    auto& p = *impl_;
    if (p.closed)
        return;
    p.closed = true;
    p.map.disconnect();
    p.unmap.disconnect();
    p.stop();
    p.reset_data();
    p.frame.count = 0;
    p.active_groups.clear();
    p.stream.reset();
}
bool WaveformWidget::is_gpu_active() const noexcept { return impl_->gpu; }
} // namespace canopy::ui
