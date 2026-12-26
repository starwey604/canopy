#pragma once
#include "canopy/telemetry.h"
#include <gtkmm/box.h>
#include <memory>

namespace canopy::ui {

class WaveformWidget final : public Gtk::Box {
public:
    explicit WaveformWidget(std::shared_ptr<const TelemetryStream> stream = {});
    ~WaveformWidget() override;

    void set_stream(std::shared_ptr<const TelemetryStream> stream);
    void set_paused(bool paused);
    bool paused() const noexcept;

    void set_time_window_s(double seconds); // clamped to [0.5, 30.0]; presets 2/5/10/30
    double time_window_s() const noexcept;

    void set_stacked_lanes(bool stacked);   // true = synchronized group lanes (default)
    bool stacked_lanes() const noexcept;

    void set_channel_visible(size_t index, bool visible);
    bool channel_visible(size_t index) const noexcept;

    void clear_view();                      // sets display start floor to current write_seq

    // Called by DeviceDetailWindow before close/unrealize to detach tick callback cleanly.
    void on_window_closing();

    // True while mapped on a native display unless CANOPY_WAVEFORM_SOFTWARE=1.
    bool is_gpu_active() const noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace canopy::ui
