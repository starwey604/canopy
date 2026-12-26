#pragma once
#include "canopy/telemetry.h"
#include <algorithm>
#include <limits>
#include <vector>

namespace canopy::ui {
struct PlotVertex {
    float x_px, y_px, dist_px;
};
static_assert(sizeof(PlotVertex) == 12);

inline double nice_step(double step) noexcept {
    if (!(step > 0))
        return 1;
    const double base = std::pow(10., std::floor(std::log10(step)));
    const double f = step / base;
    return (f <= 1 ? 1 : f <= 2 ? 2 : f <= 5 ? 5 : 10) * base;
}

// Times are in microseconds. A signed origin also accommodates recordings starting at t=0.
struct PlotScale {
    double start, end, x, width, top, height, low, high;
    float px(double time) const { return float(x + width * ((time - start) / (end - start))); }
    float py(double value) const { return float(top + height * ((high - value) / (high - low))); }
};

// Reserve 2*N for arbitrary discontinuities. Continuous signals need at most 4096 vertices;
// with gaps, each additional run in the same column needs its own extrema and sentinel.
inline void decimate_channel(std::span<const TelemetrySample> samples, size_t ch, const PlotScale& scale,
                             std::vector<PlotVertex>& out) {
    out.clear();
    const int buckets = std::clamp(int(std::ceil(scale.width)), 64, 2048);
    const bool raw = samples.size() <= size_t(buckets * 2);
    const double factor = buckets / (scale.end - scale.start);
    auto emit = [&](size_t i) {
        const auto& s = samples[i];
        float x = scale.px(s.timestamp_us), y = scale.py(s.values[ch]), dist = 0;
        if (!out.empty() && !std::isnan(out.back().y_px)) {
            auto& p = out.back();
            dist = p.dist_px + std::hypot(x - p.x_px, y - p.y_px);
        }
        out.push_back({x, y, dist});
    };
    int column = -1;
    size_t lo = 0, hi = 0;
    auto flush = [&] {
        if (column < 0)
            return;
        emit(std::min(lo, hi));
        if (lo != hi)
            emit(std::max(lo, hi));
        column = -1;
    };
    for (size_t i = 0; i < samples.size(); ++i) {
        const auto& s = samples[i];
        bool valid = s.has(ch) && std::isfinite(s.values[ch]);
        if (!valid || (i && s.timestamp_us - samples[i - 1].timestamp_us > 500000)) {
            flush();
            if (!out.empty() && !std::isnan(out.back().y_px))
                out.push_back({scale.px(s.timestamp_us), std::numeric_limits<float>::quiet_NaN(), 0});
            if (!valid)
                continue;
        }
        if (raw) {
            emit(i);
            continue;
        }
        int next = std::clamp(int((s.timestamp_us - scale.start) * factor), 0, buckets - 1);
        if (column != next) {
            flush();
            column = next;
            lo = hi = i;
        } else {
            if (s.values[ch] < samples[lo].values[ch])
                lo = i;
            if (s.values[ch] >= samples[hi].values[ch])
                hi = i;
        }
    }
    flush();
}
} // namespace canopy::ui
