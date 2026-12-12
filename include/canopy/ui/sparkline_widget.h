#pragma once
#include "canopy/session.h"
#include <gtkmm/widget.h>

namespace canopy::ui {
class SparklineWidget final : public Gtk::Widget {
public:
    SparklineWidget();
    void update(const std::array<BusSample, 60>&);

private:
    void snapshot_vfunc(const Glib::RefPtr<Gtk::Snapshot>&) override;
    std::array<double, 60> values_{};
};
} // namespace canopy::ui
