#include "canopy/devices/robstride.h"
#include <algorithm>

namespace canopy {
namespace {
using enum rs::Comm;
using Mode = RobStrideControlMode;
struct Motor {
    uint8_t id, host{0xfd};
    std::array<uint8_t, 8> uid;
    RobStrideLimits l;
    rs::ParamTable table;
    std::array<double, 0x2f> p{}, flash{};
    bool enabled{}, active{}, report_fault{};
    uint8_t baud{1}, protocol{};
    rs::Faults faults{};
    RobStrideMotion motion{};
    double position{}, velocity{}, torque{}, temperature{26}, last_report{}, silence{};

    Motor(uint8_t id, RobStrideModel model, std::array<uint8_t, 8> uid)
        : id(id), uid(uid), l(rs::preset(model).limits), table(rs::parameters(l)) {
        p[0x0b] = l.t_max;
        p[0x10] = .17;
        p[0x11] = .012;
        p[0x14] = p[0x21] = .1;
        p[0x17] = l.v_max;
        p[0x18] = l.i_max;
        p[0x1c] = 48;
        p[0x1e] = 40;
        p[0x1f] = 6;
        p[0x20] = .02;
        p[0x22] = 20;
        p[0x24] = p[0x25] = p[0x2e] = 10;
        p[0x26] = 1;
        flash = p;
    }
    Mode mode() const { return Mode(uint8_t(p[5])); }
    void stop() {
        enabled = false;
        motion = {};
        torque = p[6] = p[0xa] = 0;
        p[0x16] = position;
    }
    void step(double dt) {
        silence += dt;
        if (enabled && p[0x28] && silence > p[0x28] / 20000.)
            stop();
        // Output-side inertia with viscous drag. PP brakes from remaining distance.
        constexpr double inertia = .04, drag = .06;
        double effort = 0;
        if (enabled) {
            if (mode() == Mode::Motion) {
                effort = motion.t_ff + motion.kp * std::remainder(motion.p_des - position, 2 * l.p_max) +
                         motion.kd * (motion.v_des - velocity);
            } else if (mode() == Mode::Current) {
                effort = p[6] * l.t_max / l.i_max;
            } else {
                double target = p[0xa], accel = p[0x22];
                if (mode() != Mode::Velocity) {
                    double error = p[0x16] - position;
                    double cap = p[0x17];
                    accel = 1000;
                    if (mode() == Mode::PositionPP) {
                        cap = std::min(p[0x24], std::sqrt(2 * p[0x2e] * std::abs(error)));
                        accel = std::abs(velocity) > cap ? p[0x2e] : p[0x25];
                    }
                    target = std::clamp(error * p[0x1e], -cap, cap);
                }
                double a = std::clamp((target - velocity) * p[0x1f] / inertia, -accel, accel);
                effort = inertia * a + drag * velocity;
            }
        }
        double limit = std::min(p[0xb], p[0x18] * l.t_max / l.i_max);
        torque = std::clamp(effort, -limit, limit);
        velocity = std::clamp(velocity + dt * (torque - drag * velocity) / inertia, -l.v_max, l.v_max);
        position += velocity * dt;
        temperature += dt * (26 + 40 * std::pow(torque / l.t_max, 2) - temperature) * .1;
    }
    CanFrame identity() const {
        auto f = rs::frame(GetDeviceId, id, 0xfe);
        std::ranges::copy(uid, f.data.begin());
        return f;
    }
    CanFrame feedback(rs::Comm op = Feedback) const {
        auto mask = faults.fault_mask;
        uint8_t bits = 0;
        if (mask & 4)
            bits |= 1;
        if (mask & 0x1003a)
            bits |= 2;
        if (mask & 1)
            bits |= 4;
        if (mask & 0x300)
            bits |= 8;
        if (mask & 0x4000)
            bits |= 16;
        if (mask & 0x80)
            bits |= 32;
        return rs::feedback(op, id, host,
                            {std::remainder(position, 2 * l.p_max), velocity, torque, temperature,
                             uint8_t(enabled ? 2 : 0), bits},
                            l);
    }
    std::optional<CanFrame> handle(const CanFrame& f, double now) {
        auto op = rs::comm(f);
        auto matches = [&](const CanFrame& expected) {
            return std::equal(f.data.begin(), f.data.begin() + 8, expected.data.begin());
        };
        if (op != OperationControl) {
            if (!rs::valid_ids(id, rs::sender(f)) || (op != SetCanId && rs::status(f)))
                return {};
            host = rs::sender(f);
        }
        silence = 0;
        auto arg = f.data[6];
        if (op >= SaveParams && !matches(rs::request(op, host, id, arg)))
            return {};
        switch (op) {
        case GetDeviceId:
            if (!matches(rs::request(GetDeviceId, host, id)))
                return {};
            return identity();
        case OperationControl:
            if (enabled && mode() == Mode::Motion)
                motion = rs::decode_motion(f, l);
            break;
        case Enable:
            if (!faults.fault_mask) {
                if (!enabled)
                    p[0x16] = position;
                enabled = true;
            }
            break;
        case Stop:
            if (matches(rs::version_request(host, id))) {
                auto r = feedback();
                r.data = {0, 0xc4, 0x56, 1, 0, 6, 1};
                return r;
            }
            stop();
            if (f.data[0] == 1)
                faults = {};
            break;
        case SetZero:
            if (mode() == Mode::PositionPP || f.data[0] != 1)
                return {};
            motion = {};
            position = p[0x16] = p[6] = p[0xa] = 0;
            break;
        case SetCanId:
            if (!rs::valid_ids(rs::status(f), host))
                return {};
            id = rs::status(f);
            return identity();
        case ReadParam:
        case WriteParam: {
            auto i = rs::index(f);
            auto m = std::ranges::find(table, i, &rs::ParamMeta::index);
            if (op == ReadParam) {
                p[0x19] = position;
                p[0x1a] = torque * l.i_max / l.t_max;
                p[0x1b] = velocity;
                if (m == table.end())
                    return rs::param_reply(id, host, i, {});
                return rs::param_reply(id, host, i, p[i - 0x7000]);
            }
            auto v = rs::value(f);
            if (m == table.end() || !m->accepts(v) || (enabled && i == 0x7005))
                return {};
            p[i - 0x7000] = v;
            break;
        }
        case SaveParams: flash = p; break;
        case SetBaudrate:
            if (arg < 1 || arg > 4)
                return {};
            baud = arg;
            return identity();
        case ActiveReport:
            if (arg > 1)
                return {};
            active = arg;
            last_report = now;
            return feedback(ActiveReport);
        case SetProtocol:
            if (arg > 2)
                return {};
            protocol = arg; // takes effect on power cycle
            return identity();
        default: return {};
        }
        return feedback();
    }
};
class Node final : public VirtualRobStrideBusNode {
    std::array<Motor, 2> motors_{Motor(127, RobStrideModel::EL05, {5, 0, 'E', 'L', 5, 0, 0, 127}),
                                 Motor(1, RobStrideModel::RS00, {0, 0, 'R', 'S', 0, 0, 0, 1})};
    double now_{};
    Motor* find(uint8_t id) {
        auto it = std::ranges::find(motors_, id, &Motor::id);
        return it == motors_.end() ? nullptr : &*it;
    }

public:
    bool inject_fault(uint8_t id, uint32_t mask, uint32_t warning) override {
        auto m = find(id);
        if (!m)
            return false;
        m->faults = {mask, warning};
        m->report_fault = true;
        if (mask)
            m->stop();
        return true;
    }
    void advance(double dt) override {
        while (dt > 0) {
            double step = std::min(dt, .001);
            for (auto& m : motors_)
                m.step(step);
            dt -= step;
        }
    }
    void disarm() override {
        for (auto& m : motors_)
            m.stop();
    }
    void poll_periodic(double now, const Emit& emit) override {
        now_ = now;
        for (auto& m : motors_) {
            if (m.report_fault) {
                m.report_fault = false;
                emit(rs::fault_report(m.id, m.host, m.faults));
            }
            if (m.active && now - m.last_report + 1e-9 >= .005 * (1 + m.p[0x26])) {
                m.last_report = now;
                emit(m.feedback(ActiveReport));
            }
        }
    }
    void on_tx(const CanFrame& f, const Emit& emit) override {
        if (!rs::valid_frame(f) || (rs::comm(f) == SetCanId && find(rs::status(f))))
            return;
        if (auto m = find(rs::target(f)))
            if (auto r = m->handle(f, now_))
                emit(*r);
    }
};
} // namespace
std::unique_ptr<VirtualRobStrideBusNode> make_virtual_robstride_bus_node() {
    return std::make_unique<Node>();
}
} // namespace canopy
