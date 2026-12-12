#include "canopy/ui/sparkline_widget.h"
#include <gtkmm/snapshot.h>
#include <algorithm>
namespace canopy::ui {
SparklineWidget::SparklineWidget() : Glib::ObjectBase("CanopySparkline"), Gtk::Widget() {
    set_size_request(100, 32);
    add_css_class("canopy-spark");
    set_tooltip_text("最近 60 秒 · 估算总线负载（自动缩放）");
}
void SparklineWidget::update(const std::array<BusSample, 60>& samples) {
    std::array<double, 60> values;
    std::ranges::transform(samples, values.begin(), &BusSample::load_percent);
    if (values_ != values) {
        values_ = values;
        queue_draw();
    }
}
void SparklineWidget::snapshot_vfunc(const Glib::RefPtr<Gtk::Snapshot>& snapshot) {
    const int w = get_width(), h = get_height();
    auto cr = snapshot->append_cairo(Gdk::Graphene::Rect(0, 0, w, h));
    double peak = std::max(1., std::ranges::max(values_));
    for (size_t i = 0; i < values_.size(); ++i)
        cr->line_to((w - 3) * i / 59., h - 3 - values_[i] / peak * (h - 6));
    auto c = get_color();
    cr->set_source_rgb(c.get_red(), c.get_green(), c.get_blue());
    cr->set_line_width(1.7);
    cr->stroke_preserve();
    cr->line_to(w - 3, h);
    cr->line_to(0, h);
    cr->set_source_rgba(c.get_red(), c.get_green(), c.get_blue(), 0.17);
    cr->fill();
    cr->set_source_rgb(c.get_red(), c.get_green(), c.get_blue());
    cr->arc(w - 3, h - 3 - values_.back() / peak * (h - 6), 2.4, 0, 6.284);
    cr->fill();
}
} // namespace canopy::ui
