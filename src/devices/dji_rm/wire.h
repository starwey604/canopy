#pragma once
#include "canopy/devices/dji_rm.h"
#include <algorithm>
#include <numbers>
#include <cmath>
#include <stdexcept>
namespace canopy::dji {
constexpr int voltage_raw = 25000;
struct Mechanics {
    double gear, kt;
};
inline double automatic_kt(const DjiSpec& spec, double gear) {
    return gear == spec.gear ? spec.kt : spec.kt_rotor * gear;
}
inline Mechanics mechanics(const DjiBindConfig& c, const DjiSpec& spec) {
    double gear = c.custom_gear_ratio.value_or(spec.gear);
    double kt = c.custom_kt.value_or(automatic_kt(spec, gear));
    if (!std::isfinite(gear) || gear <= 0 || !std::isfinite(kt) || kt <= 0)
        throw std::invalid_argument("Invalid DJI gear ratio or Kt");
    return {gear, kt};
}
constexpr double turn = 2 * std::numbers::pi;
inline int word(const CanFrame& f, int i) {
    return int16_t(uint16_t(f.data[i]) << 8 | f.data[i + 1]);
}
inline std::array<uint8_t, 2> bytes(int v) {
    return {uint8_t(uint16_t(v) >> 8), uint8_t(v)};
}
inline bool classic(const CanFrame& f) {
    return !f.extended && !f.fd && !f.brs && !f.rtr && !f.error && f.dlc == 8;
}
inline bool feedback(const CanFrame& f) {
    return classic(f) && f.source == FrameSource::Rx && f.id >= 0x201 && f.id <= 0x20b && f.data[0] < 32;
}
inline bool voltage(const DjiBindConfig& c) {
    return c.model == DjiModel::GM6020 && c.drive == DjiDriveMode::Voltage;
}
inline double amp_limit(const DjiState& s) {
    auto& m = s.mech;
    auto limit = std::min(m.current_limit_a, m.torque_limit_nm / m.kt_effective);
    return voltage(s.config) ? limit : std::min(limit, m.soft_output_limit);
}
} // namespace canopy::dji
