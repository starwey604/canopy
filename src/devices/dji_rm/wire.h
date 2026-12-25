#pragma once
#include "canopy/devices/dji_rm.h"
#include <numbers>
namespace canopy::dji {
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
inline bool voltage(DjiBindConfig c) {
    return c.model == DjiModel::GM6020 && c.drive == DjiDriveMode::Voltage;
}
} // namespace canopy::dji
