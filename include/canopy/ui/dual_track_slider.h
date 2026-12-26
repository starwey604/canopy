#pragma once
#include "canopy/device_profile.h"
#include <gtkmm/box.h>
#include <gtkmm/drawingarea.h>
#include <gtkmm/label.h>
#include <gtkmm/scale.h>
#include <optional>
#include <string>

namespace canopy::ui {

struct SliderConfig {
    double min{-12.5};
    double max{12.5};
    double step{0.001};
    double page_step{0.1};
    int precision{3};
    std::string unit{"rad"};
    std::string caption{"软限位"};
    bool show_zero_bar{true};
    bool operator==(const SliderConfig&) const = default;
};

class DualTrackSlider final : public Gtk::Box {
public:
    explicit DualTrackSlider(const MotorRanges& limits); // backward-compatible ctor
    explicit DualTrackSlider(SliderConfig cfg);

    // Dynamically reconfigure slider bounds, steps, unit, and tick captions on mode switch.
    // Never emits `changed`.
    void configure(const SliderConfig& cfg);

    void update(double target, std::optional<double> measured, bool enabled);
    sigc::signal<void(double)> changed;

private:
    void draw(const Cairo::RefPtr<Cairo::Context>&, int, int);

    std::optional<SliderConfig> cfg_;
    Gtk::DrawingArea plot_;
    Gtk::Scale scale_;
    Gtk::Label target_, measured_;
    Gtk::Label tick_lo_, tick_mid_, tick_hi_;
    std::optional<double> position_;
    bool syncing_{false};
};

} // namespace canopy::ui
