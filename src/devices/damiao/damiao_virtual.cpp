#include "canopy/devices/damiao.h"
#include "canopy/virtual_wisp_usb.h"
#include <cmath>
#include <algorithm>
namespace canopy {
class VirtualDamiaoNode final : public IVirtualBusNode {
    struct Motor {
        bool enabled{};
        MotorTarget target{};
        double position{}, velocity{}, torque{}, temperature{26};
    };
    std::array<Motor, 3> motors_{};
    DamiaoMitCodec codec_;
    unsigned hz_;
    double due_{};

public:
    CanFrame feedback(uint8_t id) const;
    explicit VirtualDamiaoNode(unsigned hz) : hz_(hz) {}
    void advance(double) override;
    void disarm() override;
    void set_telemetry_hz(unsigned hz) override {
        hz_ = hz;
        due_ = 0;
    }
    void on_tx(const CanFrame&, const Emit&) override;
    void poll_periodic(double now, const Emit& emit) override {
        if (!hz_ || now < due_)
            return;
        for (int i = 1; i <= 3; ++i)
            emit(feedback(i));
        due_ = now + 1. / hz_;
    }
};
std::unique_ptr<IVirtualBusNode> make_virtual_damiao_node(unsigned hz) {
    return std::make_unique<VirtualDamiaoNode>(hz);
}
// Compatibility accessor for callers inspecting the bus's built-in node.
CanFrame VirtualCanBus::feedback(uint8_t id) const {
    return static_cast<const VirtualDamiaoNode&>(*nodes_.front()).feedback(id);
}
void VirtualDamiaoNode::advance(double seconds) {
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
void VirtualDamiaoNode::disarm() {
    for (auto& m : motors_) {
        m.target = {};
        m.enabled = false;
        m.torque = m.velocity = 0;
    }
}
CanFrame VirtualDamiaoNode::feedback(uint8_t id) const {
    auto& m = motors_.at(id - 1);
    return codec_.encode_feedback(0x10 + id, {uint8_t(m.enabled), id, m.position, m.velocity, m.torque,
                                              uint8_t(m.temperature + 2), uint8_t(m.temperature)});
}
void VirtualDamiaoNode::on_tx(const CanFrame& f, const Emit& emit) {
    if (f.id < 1 || f.id > 3 || f.extended || f.fd || f.rtr || f.error || f.dlc != 8)
        return;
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
    emit(feedback(f.id));
}
} // namespace canopy
