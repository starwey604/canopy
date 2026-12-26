#include "canopy/ui/dual_track_slider.h"
#include "widgets.h"
#include <gtkmm/overlay.h>
#include <gtkmm/adjustment.h>
#include <cmath>
namespace canopy::ui {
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
    tick_lo_.set_hexpand(true);
    tick_lo_.set_xalign(0);
    tick_hi_.set_hexpand(true);
    tick_hi_.set_xalign(1);
    ticks.append(tick_lo_);
    ticks.append(tick_mid_);
    ticks.append(tick_hi_);
    ticks.add_css_class("canopy-muted");
    ticks.add_css_class("canopy-small");
    append(ticks);
    configure(cfg);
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
    text(tick_lo_, std::format("{:+.2f}", cfg.min));
    text(tick_mid_, std::format("{} · {}", cfg.caption, cfg.unit));
    text(tick_hi_, std::format("{:+.2f}", cfg.max));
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
