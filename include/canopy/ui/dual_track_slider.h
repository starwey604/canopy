#pragma once
#include "canopy/device_profile.h"
#include <gtkmm/box.h>
#include <gtkmm/drawingarea.h>
#include <gtkmm/label.h>
#include <gtkmm/scale.h>
#include <optional>

namespace canopy::ui {
class DualTrackSlider final : public Gtk::Box {
public:
    explicit DualTrackSlider(const MotorRanges& limits);
    void update(double target, std::optional<double> measured, bool enabled);
    sigc::signal<void(double)> changed;

private:
    void draw(const Cairo::RefPtr<Cairo::Context>&, int, int);
    Gtk::DrawingArea plot_;
    Gtk::Scale scale_;
    Gtk::Label target_, measured_;
    std::optional<double> position_;
    bool syncing_{};
};
} // namespace canopy::ui
