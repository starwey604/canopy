#include "canopy/virtual_wisp_usb.h"
#include <cmath>
#include <algorithm>
namespace canopy {
void VirtualCanBus::advance(double seconds) {
    // Integrate in bounded steps even after a delayed timer tick.
    for (double remaining = std::min(seconds, 0.05); remaining > 0; remaining -= 0.001) {
        double dt = std::min(remaining, 0.001);
        for (auto& m : motors_) {
            auto& t = m.target;
            m.torque =
                m.enabled ? std::clamp(t.kp * (t.p_des - m.position) + t.kd * (t.v_des - m.velocity) + t.t_ff,
                                       -10., 10.)
                          : 0;
            m.velocity += dt * (m.torque - 0.35 * m.velocity) / 0.045;
            m.position += dt * m.velocity;
            m.temperature += dt * (0.15 * std::abs(m.torque) + 0.03 * (26 - m.temperature));
        }
    }
}
void VirtualCanBus::disarm() {
    for (auto& m : motors_) {
        m.target = {};
        m.enabled = false;
        m.torque = m.velocity = 0;
    }
}
CanFrame VirtualCanBus::feedback(uint8_t id) const {
    auto& m = motors_.at(id - 1);
    return codec_.encode_feedback(0x10 + id, {uint8_t(m.enabled), id, m.position, m.velocity, m.torque,
                                              uint8_t(m.temperature + 2), uint8_t(m.temperature)});
}
std::optional<CanFrame> VirtualCanBus::transmit(const CanFrame& f) {
    ++transmissions_;
    if (f.id < 1 || f.id > 3 || f.extended || f.fd || f.rtr || f.error || f.dlc != 8)
        return {};
    auto& m = motors_[f.id - 1];
    auto& p = DeviceProfile::dm4310();
    auto is = [&](const MotorCommand& bytes) {
        return std::equal(bytes.begin(), bytes.end(), f.data.begin());
    };
    if (is(p.enable)) {
        m.enabled = true;
        m.target = {};
    } else if (is(p.disable)) {
        m.enabled = false;
        m.target = {};
        m.torque = 0;
    } else if (is(p.set_zero)) {
        m.position = 0;
        m.target = {};
    } else if (auto cmd = codec_.decode_command(f); cmd && m.enabled)
        m.target = *cmd;
    return feedback(f.id);
}
} // namespace canopy
