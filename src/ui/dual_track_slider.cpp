#include "canopy/ui/dual_track_slider.h"
#include "widgets.h"
#include <gtkmm/adjustment.h>
#include <gtkmm/eventcontrollerfocus.h>
#include <gtkmm/eventcontrollerkey.h>
#include <gtkmm/overlay.h>
#include <charconv>
#include <cmath>

namespace canopy::ui {
namespace {
std::string format_bound(double v, int precision) {
    return std::abs(v) >= 10000 ? std::format("{:+.6g}", v)
                                : std::format("{:+.{}f}", v, std::min(precision, 2));
}
std::optional<double> parse_bound(std::string_view input) {
    constexpr auto spaces = " \t\n\r\f\v";
    auto start = input.find_first_not_of(spaces);
    if (start == input.npos)
        return {};
    input = input.substr(start, input.find_last_not_of(spaces) - start + 1);
    if (input.starts_with('+')) {
        input.remove_prefix(1);
        if (input.starts_with('-'))
            return {};
    }
    double value;
    auto end = input.data() + input.size();
    auto [ptr, err] = std::from_chars(input.data(), end, value);
    if (err != std::errc{} || ptr != end || !std::isfinite(value))
        return {};
    return value;
}
} // namespace

void SliderConfig::apply_window(const std::optional<std::pair<double, double>>& bounds, double target) {
    auto clamp = [&](double v) { return std::clamp(v, hard_min, hard_max); };
    if (bounds) {
        double lo = clamp(bounds->first), hi = clamp(bounds->second);
        if (lo < hi) {
            min = lo;
            max = hi;
        }
    }
    // A typed target may extend the visible window without changing the saved bounds.
    target = clamp(target);
    min = std::min(clamp(min), target);
    max = std::max(clamp(max), target);
}

DualTrackSlider::DualTrackSlider(const MotorRanges& limits)
    : DualTrackSlider(SliderConfig{.min = limits.p_min, .max = limits.p_max}) {
}
DualTrackSlider::DualTrackSlider(SliderConfig cfg) : Gtk::Box(Gtk::Orientation::VERTICAL, 1) {
    auto& values = box();
    expand(target_);
    target_.add_css_class("canopy-target");
    measured_.add_css_class("canopy-measured");
    values.append(target_);
    values.append(measured_);
    append(values);
    auto& layer = *Gtk::make_managed<Gtk::Overlay>();
    plot_.set_content_height(32);
    plot_.set_draw_func(sigc::mem_fun(*this, &DualTrackSlider::draw));
    layer.set_child(plot_);
    scale_.set_draw_value(false);
    scale_.add_css_class("canopy-dual-slider");
    scale_.signal_value_changed().connect([this] {
        plot_.queue_draw();
        if (!syncing_ && scale_.is_sensitive())
            changed.emit(scale_.get_value());
    });
    scale_.signal_state_flags_changed().connect([this](Gtk::StateFlags) { plot_.queue_draw(); });
    layer.add_overlay(scale_);
    append(layer);
    auto& ticks = box();
    setup_bound(bound_lo_);
    setup_bound(bound_hi_);
    tick_mid_.set_hexpand(true);
    tick_mid_.set_halign(Gtk::Align::CENTER);
    ticks.append(bound_lo_);
    ticks.append(tick_mid_);
    ticks.append(bound_hi_);
    ticks.add_css_class("canopy-muted");
    ticks.add_css_class("canopy-small");
    append(ticks);
    configure(cfg);
}
void DualTrackSlider::setup_bound(Bound& entry) {
    bool lower = &entry == &bound_lo_;
    entry.set_name(lower ? "slider-bound-min" : "slider-bound-max");
    entry.add_css_class("canopy-slider-bound");
    entry.add_css_class("canopy-mono");
    entry.set_width_chars(8);
    entry.set_max_width_chars(11);
    entry.set_alignment(lower ? 0.f : 1.f);
    entry.signal_changed().connect([this, &entry, lower] {
        if (syncing_)
            return;
        entry.dirty = true;
        auto v = parse_bound(entry.get_text().raw());
        bool valid = v && (lower ? *v < cfg_->max : *v > cfg_->min);
        style(entry, "canopy-invalid", !valid);
    });
    auto commit = [this, &entry] { commit_bound(entry); };
    entry.signal_activate().connect(commit);
    auto focus = Gtk::EventControllerFocus::create();
    focus->signal_leave().connect(commit);
    entry.add_controller(focus);
    auto keys = Gtk::EventControllerKey::create();
    keys->set_propagation_phase(Gtk::PropagationPhase::CAPTURE);
    keys->signal_key_pressed().connect(
        [this, &entry](guint key, guint, Gdk::ModifierType) {
            if (key != GDK_KEY_Escape)
                return false;
            restore_bound(entry);
            return true;
        },
        false);
    entry.add_controller(keys);
}
void DualTrackSlider::restore_bound(Bound& entry) {
    double value = &entry == &bound_lo_ ? cfg_->min : cfg_->max;
    syncing_ = true;
    entry.set_text(format_bound(value, cfg_->precision));
    syncing_ = false;
    entry.dirty = false;
    style(entry, "canopy-invalid", false);
}
void DualTrackSlider::commit_bound(Bound& entry) {
    // Don't reparse a rounded display value on blur after Enter or Escape.
    auto& cfg = *cfg_;
    if (!entry.dirty || !cfg.editable_bounds)
        return restore_bound(entry);
    auto parsed = parse_bound(entry.get_text().raw());
    if (!parsed)
        return restore_bound(entry);
    double value = std::clamp(*parsed, cfg.hard_min, cfg.hard_max);
    bool lower = &entry == &bound_lo_;
    double lo = lower ? value : cfg.min, hi = lower ? cfg.max : value;
    if (lo >= hi || (lo == cfg.min && hi == cfg.max))
        return restore_bound(entry);
    cfg.min = lo;
    cfg.max = hi;
    syncing_ = true;
    scale_.set_range(lo, hi);
    syncing_ = false;
    restore_bound(entry);
    plot_.queue_draw();
    bounds_changed.emit(lo, hi);
}
void DualTrackSlider::configure(const SliderConfig& cfg) {
    if (cfg == cfg_)
        return;
    cfg_ = cfg;
    syncing_ = true;
    scale_.set_range(cfg.min, cfg.max);
    scale_.set_digits(cfg.precision);
    scale_.set_increments(cfg.step, cfg.page_step);
    syncing_ = false;
    for (auto* entry : {&bound_lo_, &bound_hi_}) {
        entry->set_editable(cfg.editable_bounds);
        entry->set_can_focus(cfg.editable_bounds);
        auto title = entry == &bound_lo_ ? "下限" : "上限";
        std::string tip = title;
        if (cfg.editable_bounds) {
            tip = std::format("点击可调{}", title);
            if (cfg.hard_max >= 1e5)
                tip += " (Enter 确认 / Esc 取消)";
            else
                tip += std::format(" · 允许范围 [{}, {}] {}", format_bound(cfg.hard_min, cfg.precision),
                                   format_bound(cfg.hard_max, cfg.precision), cfg.unit);
        }
        entry->set_tooltip_text(tip);
        if ((entry->get_state_flags() & Gtk::StateFlags::FOCUS_WITHIN) == Gtk::StateFlags{})
            restore_bound(*entry);
    }
    text(tick_mid_, std::format("{} · {}", cfg.caption, cfg.unit));
    update(scale_.get_value(), position_, scale_.get_sensitive());
    plot_.queue_draw();
}
void DualTrackSlider::update(double target, std::optional<double> measured, bool enabled) {
    syncing_ = true;
    scale_.set_sensitive(enabled);
    scale_.set_value(target);
    syncing_ = false;
    text(target_, std::format("目标   {:+.{}f} {}", target, cfg_->precision, cfg_->unit));
    text(measured_,
         measured ? std::format("实测   {:+.{}f} {}", *measured, cfg_->precision, cfg_->unit) : "实测   —");
    if (position_ != measured) {
        position_ = measured;
        plot_.queue_draw();
    }
}
void DualTrackSlider::draw(const Cairo::RefPtr<Cairo::Context>& cr, int width, int height) {
    double left = 11, right = width - left, y = height / 2.;
    auto range = scale_.get_adjustment();
    auto x = [&](double value) {
        return left + (right - left) *
                          std::clamp((value - range->get_lower()) / (range->get_upper() - range->get_lower()),
                                     0., 1.);
    };
    auto color = [&](Gtk::Label& l, double a = 1.) {
        auto c = l.get_color();
        cr->set_source_rgba(c.get_red(), c.get_green(), c.get_blue(), a);
    };
    color(target_, .13);
    cr->rectangle(left, y - 8, right - left, 16);
    cr->fill();
    color(target_, .4);
    cr->rectangle(left, y - 1, right - left, 2);
    cr->fill();
    for (int n = 0; n <= 10; ++n) {
        double h = n % 5 ? 3 : 7;
        cr->rectangle(std::round(left + (right - left) * n / 10.), y - h, 1, h * 2);
        cr->fill();
    }
    if (position_) {
        color(measured_);
        double px = x(*position_);
        if (cfg_->show_zero_bar) {
            cr->rectangle(x(0), y + 2, px - x(0), 4);
            cr->fill();
        }
        cr->rectangle(std::round(px) - 1, y - 12, 2, 25);
        cr->fill();
    }
    auto flags = scale_.get_state_flags();
    bool hover = (flags & (Gtk::StateFlags::PRELIGHT | Gtk::StateFlags::ACTIVE)) != Gtk::StateFlags::NORMAL;
    double tx = x(scale_.get_value());
    color(target_, scale_.is_sensitive() ? 1. : .6);
    cr->arc(tx, y, hover ? 9 : 7, 0, 6.284);
    cr->fill();
    cr->set_source_rgb(1, 1, 1);
    cr->arc(tx, y, 3, 0, 6.284);
    cr->fill();
}
} // namespace canopy::ui
