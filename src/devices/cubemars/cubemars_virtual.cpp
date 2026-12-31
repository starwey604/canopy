#include "canopy/devices/cubemars.h"
#include <algorithm>
#include <cmath>
#include <numbers>

namespace canopy {
namespace {
using cm::Packet;
using enum cm::Packet;
using Proto = CubeMarsProtocol;

int32_t be32(const uint8_t* p) {
    return int32_t((uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | p[3]);
}
int16_t be16(const uint8_t* p) {
    return int16_t((uint16_t(p[0]) << 8) | p[1]);
}

struct Motor {
    uint8_t id;
    Proto proto;
    CubeMarsLimits l;
    bool enabled{}, fault_pending{}, v2_mit_mode{};
    uint8_t error_code{};
    // V4 CAN parameters (indexed 0x00..0x10).
    std::array<uint32_t, 0x11> params{}, flash{};
    uint16_t v3_frame_mask{};
    // Physics state (output shaft SI).
    double position_rad{}, velocity_rad_s{}, iq_a{}, temp_c{27.0}, motor_temp_c{29.0};
    double last_report{}, silence{};
    // Active command state.
    Packet active_cmd{Disable};
    double cmd_duty{}, cmd_iq{}, cmd_brake{}, cmd_erpm{}, cmd_pos_deg{}, cmd_pos_spd_erpm{}, cmd_pos_acc{};
    CubeMarsMit cmd_mit{};

    Motor(uint8_t drive_id, CubeMarsModel model, Proto protocol)
        : id(drive_id), proto(protocol), l(cm::preset(model).limits) {
        params[0x00] = id;
        params[0x01] = 1; // Default Q&A mode so passive discovery tests stay quiet until probed.
        params[0x02] = protocol == Proto::V4 ? 10 : 3; // 5M CAN FD or 1M CAN 2.0
        params[0x03] = 50;                             // 50 Hz when periodic enabled
        params[0x04] = 0;                              // timeout off
        params[0x05] = 0;                              // classic 8B feedback
        params[0x06] = 0;                              // CAN_INDEX
        params[0x07] = 0x10;                           // MSG_ID
        params[0x10] = 0;
        flash = params;
    }

    uint16_t frame_mask() const noexcept {
        return proto == Proto::V4 ? uint16_t(params[0x05]) : v3_frame_mask;
    }
    bool uses_fd() const noexcept { return proto == Proto::V4 && params[0x02] >= 8; }

    void stop() {
        enabled = false;
        active_cmd = Disable;
        iq_a = cmd_duty = cmd_iq = cmd_brake = cmd_erpm = 0;
        cmd_mit = {};
    }

    void step(double dt) {
        silence += dt;
        if (enabled && proto == Proto::V4 && params[0x04] > 0 && silence > params[0x04] * 1e-3)
            stop();
        constexpr double inertia = 0.035, drag = 0.05;
        double torque = 0.0;
        if (enabled && !error_code) {
            switch (active_cmd) {
            case SetMit:
                torque = cmd_mit.t_ff + cmd_mit.kp * (cmd_mit.p_des - position_rad) +
                         cmd_mit.kd * (cmd_mit.v_des - velocity_rad_s);
                break;
            case SetCurrent: torque = cmd_iq * l.kt; break;
            case SetDuty: torque = cmd_duty * l.t_max; break;
            case SetBrake:
                torque = -std::copysign(std::min(std::abs(velocity_rad_s) * 2.0, cmd_brake * l.kt),
                                        velocity_rad_s);
                break;
            case SetRpm: {
                double target_v = cm::erpm_to_rad_s(cmd_erpm, l);
                torque = std::clamp((target_v - velocity_rad_s) * 1.2, -l.t_max, l.t_max);
                break;
            }
            case SetPos: {
                double target_p = cm::deg_to_rad(cmd_pos_deg);
                double target_v = std::clamp((target_p - position_rad) * 18.0, -l.v_max, l.v_max);
                torque = std::clamp((target_v - velocity_rad_s) * 1.2, -l.t_max, l.t_max);
                break;
            }
            case SetPosSpd: {
                double target_p = cm::deg_to_rad(cmd_pos_deg);
                double cap = std::max(0.1, std::abs(cm::erpm_to_rad_s(cmd_pos_spd_erpm, l)));
                double target_v = std::clamp((target_p - position_rad) * 18.0, -cap, cap);
                torque = std::clamp((target_v - velocity_rad_s) * 1.2, -l.t_max, l.t_max);
                break;
            }
            default: break;
            }
        }
        torque = std::clamp(torque, -l.t_max, l.t_max);
        iq_a = l.kt > 0 ? torque / l.kt : 0;
        velocity_rad_s =
            std::clamp(velocity_rad_s + dt * (torque - drag * velocity_rad_s) / inertia, -l.v_max, l.v_max);
        position_rad += velocity_rad_s * dt;
        temp_c += dt * (27.0 + 30.0 * std::pow(torque / l.t_max, 2) - temp_c) * 0.1;
        motor_temp_c = temp_c + 2.0;
    }

    double reported_deg() const {
        double deg = cm::rad_to_deg(position_rad);
        if (frame_mask() & 0x4000u) {
            deg = std::fmod(deg, 360.0);
            if (deg < 0)
                deg += 360.0;
        }
        return deg;
    }

    void emit_feedback(const IVirtualBusNode::Emit& emit, uint8_t err_override = 0, bool force_err = false) {
        const uint8_t err = force_err ? err_override : error_code;
        const double deg = reported_deg();
        const double erpm = cm::rad_s_to_erpm(velocity_rad_s, l);
        const uint16_t mask = frame_mask();
        const bool fd = uses_fd();
        if (proto == Proto::V4 && fd && (mask & 0x0002u)) {
            emit(cm::feedback_29_fd2(id, deg, erpm, iq_a, int8_t(std::clamp(iq_a * 0.5, -120.0, 120.0)),
                                     int8_t(motor_temp_c), int8_t(temp_c), err));
        } else if (proto == Proto::V4 && fd && (mask & 0x0001u)) {
            emit(cm::feedback_29_fd1(id, deg, erpm, iq_a, iq_a * 0.5, int8_t(temp_c), err));
        } else {
            emit(cm::feedback_29_classic(id, deg, erpm, iq_a, int8_t(temp_c), err, fd));
        }
        if (mask & 0x8000u)
            emit(cm::feedback_2a(id, deg, fd));
    }

    void apply_servo_payload(Packet pkt, const uint8_t* data, uint8_t len) {
        if (error_code)
            return;
        switch (pkt) {
        case SetDuty:
            if (len < 4)
                return;
            cmd_duty = be32(data) / 100000.0;
            active_cmd = SetDuty;
            enabled = true;
            break;
        case SetCurrent:
            if (len < 4)
                return;
            cmd_iq = be32(data) / 1000.0;
            active_cmd = SetCurrent;
            enabled = true;
            break;
        case SetBrake:
            if (len < 4)
                return;
            cmd_brake = std::abs(be32(data) / 1000.0);
            active_cmd = SetBrake;
            enabled = true;
            break;
        case SetRpm:
            if (len < 4)
                return;
            cmd_erpm = double(be32(data));
            active_cmd = SetRpm;
            enabled = true;
            break;
        case SetPos:
            if (len < 4)
                return;
            cmd_pos_deg = be32(data) / 10000.0;
            active_cmd = SetPos;
            enabled = true;
            break;
        case SetPosSpd:
            if (len < 8)
                return;
            cmd_pos_deg = be32(data) / 10000.0;
            cmd_pos_spd_erpm = double(be16(data + 4)) * 10.0;
            cmd_pos_acc = double(be16(data + 6)) * 10.0;
            active_cmd = SetPosSpd;
            enabled = true;
            break;
        case Disable: stop(); break;
        default: break;
        }
    }

    void handle_ext(const CanFrame& f, const IVirtualBusNode::Emit& emit) {
        auto pkt = cm::packet(f);
        silence = 0;
        // Handle V4 64-byte CAN FD multi-motor frames by MSG_ID + CAN_INDEX.
        if (proto == Proto::V4 && (pkt == MultiMit || pkt == MultiServo || pkt == MultiPosSpd)) {
            if (!f.fd || f.dlc < 64 || cm::drive_id(f) != uint8_t(params[0x07]))
                return;
            const size_t idx = std::min<size_t>(params[0x06], 7);
            const uint8_t* slot = f.data.data() + idx * 8;
            if (pkt == MultiMit && !error_code) {
                CanFrame single{};
                std::copy_n(slot, 8, single.data.begin());
                cmd_mit = cm::decode_mit_v3(single, l);
                active_cmd = SetMit;
                enabled = true;
            } else if (pkt == MultiServo) {
                auto sub = Packet(slot[0]);
                apply_servo_payload(sub, slot + 1, 7);
            } else if (pkt == MultiPosSpd) {
                apply_servo_payload(SetPosSpd, slot, 8);
            }
            if (params[0x01] == 1)
                emit_feedback(emit);
            return;
        }
        if (cm::drive_id(f) != id)
            return;
        switch (pkt) {
        case SetDuty:
        case SetCurrent:
        case SetBrake:
        case SetRpm:
        case SetPos:
        case SetPosSpd:
            apply_servo_payload(pkt, f.data.data(), f.dlc);
            if (proto == Proto::V3 || params[0x01] == 1)
                emit_feedback(emit);
            break;
        case SetOrigin:
            if (f.dlc >= 1) {
                position_rad = 0;
                if (proto == Proto::V3 || params[0x01] == 1)
                    emit_feedback(emit);
            }
            break;
        case SetMit:
            if (f.dlc >= 8 && !error_code) {
                cmd_mit = cm::decode_mit_v3(f, l);
                active_cmd = SetMit;
                enabled = true;
            }
            if (proto == Proto::V3 || params[0x01] == 1)
                emit_feedback(emit);
            break;
        case Disable:
            stop();
            emit_feedback(emit, 0x77, !error_code);
            break;
        case Config:
            if (proto == Proto::V4) {
                if (auto p = cm::decode_v4_param(f)) {
                    if (p->op == cm::V4Op::Read) {
                        if (auto* meta = cm::v4_parameter(p->addr)) {
                            auto reply = cm::v4_write_param(id, p->addr, params[p->addr], uses_fd());
                            reply.data[0] = uint8_t(cm::V4Op::Read);
                            emit(reply);
                        }
                    } else if (p->op == cm::V4Op::Write) {
                        if (auto* meta = cm::v4_parameter(p->addr); meta && meta->accepts(p->value)) {
                            params[p->addr] = p->value;
                            if (p->addr == 0x00 && cm::valid_id(uint8_t(p->value)))
                                id = uint8_t(p->value);
                        }
                    } else if (p->op == cm::V4Op::Save) {
                        flash = params;
                    }
                }
            } else if (proto == Proto::V3 && cm::is_v3_set_frame(f)) {
                v3_frame_mask = uint16_t(be16(f.data.data() + 6));
            }
            break;
        default: break;
        }
    }
};

class Node final : public VirtualCubeMarsBusNode {
    std::array<Motor, 2> motors_{
        Motor(104, CubeMarsModel::AK40_10, Proto::V4),
        Motor(105, CubeMarsModel::AK40_10, Proto::V3),
    };
    double now_{};

    Motor* find(uint8_t drive_id) {
        auto it = std::ranges::find(motors_, drive_id, &Motor::id);
        return it == motors_.end() ? nullptr : &*it;
    }

public:
    bool inject_fault(uint8_t drive_id, uint8_t error_code) override {
        auto* m = find(drive_id);
        if (!m)
            return false;
        m->error_code = error_code;
        m->fault_pending = true;
        if (error_code)
            m->stop();
        return true;
    }

    void advance(double dt) override {
        while (dt > 0) {
            double step = std::min(dt, 0.001);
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
            if (m.fault_pending) {
                m.fault_pending = false;
                m.emit_feedback(emit);
            }
            if (m.proto == Proto::V4 && m.params[0x01] == 0 && m.params[0x03] >= 1) {
                const double period = 1.0 / double(std::clamp<uint32_t>(m.params[0x03], 1, 2000));
                if (now - m.last_report + 1e-9 >= period) {
                    m.last_report = now;
                    m.emit_feedback(emit);
                }
            }
        }
    }

    void on_tx(const CanFrame& f, const Emit& emit) override {
        if (!cm::is_known_ext_frame(f))
            return;
        for (auto& m : motors_)
            m.handle_ext(f, emit);
    }
};
} // namespace

std::unique_ptr<VirtualCubeMarsBusNode> make_virtual_cubemars_bus_node() {
    return std::make_unique<Node>();
}
} // namespace canopy
