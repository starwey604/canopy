#include "canopy/devices/damiao.h"
#include "canopy/virtual_wisp_usb.h"
#include <algorithm>
#include <cmath>
namespace canopy {
class VirtualDamiaoNode final : public IVirtualBusNode {
    using Mode = DamiaoControlMode;
    struct Motor {
        std::array<uint32_t, 0x52> ram{}, flash{};
        DamiaoMitCodec codec{DeviceProfile::damiao_default()};
        bool enabled{};
        uint8_t fault{};
        MotorTarget target{};
        double current_limit{}, position{}, velocity{}, torque{}, integral{}, idle{}, temperature{26};
        Mode mode() const { return Mode(ram[10]); }
        double value(unsigned rid) const { return std::bit_cast<float>(ram[rid]); }
        void set(unsigned rid, float v) { ram[rid] = std::bit_cast<uint32_t>(v); }
        void reset_target() {
            target = {position};
            current_limit = integral = idle = torque = 0;
        }
        void update_ranges() { codec.set_ranges(value(21), value(22), value(23)); }
        void init(unsigned id) {
            ram[7] = 0x10 + id;
            ram[8] = id;
            ram[10] = 1;
            ram[13] = 1;
            ram[14] = 7018;
            ram[15] = 1000 + id;
            ram[16] = 14;
            ram[35] = 4;
            ram[36] = 3;
            ram[37] = 3206;
            set(0, 15);
            set(1, .14);
            set(2, 100);
            set(3, .8);
            set(4, 20);
            set(5, -20);
            set(6, 30);
            set(11, .35);
            set(12, .045);
            set(17, .732);
            set(18, .000237);
            set(19, .00424);
            set(20, 10);
            set(21, 12.5);
            set(22, 30);
            set(23, 10);
            set(24, 1000);
            set(25, .6);
            set(26, .02);
            set(27, 40);
            set(28, .5);
            set(29, 32);
            set(30, 1);
            set(31, 4);
            set(32, 40);
            set(33, 1000);
            set(34, 1000);
            set(55, 1);
            set(59, 20.52);
            set(60, 24);
            flash = ram;
        }
        void step(double dt) {
            idle += dt;
            if (enabled && ram[9] && idle >= ram[9] * .00005) {
                enabled = false;
                fault = 13;
            }
            auto& t = target;
            double cap = value(23), v = t.v_des;
            if (!enabled)
                torque = 0;
            else if (mode() == Mode::Mit)
                torque = std::clamp(t.kp * (t.p_des - position) + t.kd * (v - velocity) + t.t_ff, -cap, cap);
            else {
                if (mode() == Mode::Vel)
                    integral = std::clamp(integral + dt * value(26) * (v - velocity), -cap, cap);
                else {
                    v = std::clamp(value(27) * (t.p_des - position), -v, v);
                    if (mode() == Mode::ForcePos)
                        cap *= current_limit;
                }
                torque = std::clamp(value(25) * (v - velocity) + integral, -cap, cap);
            }
            velocity += dt * (torque - .35 * velocity) / .045;
            position += dt * velocity;
            temperature += dt * (.15 * std::abs(torque) + .03 * (26 - temperature));
        }
        void params(const CanFrame& f, const Emit& emit) {
            CanFrame req = f;
            if (req.dlc == 4 && req.data[2] == 0x33)
                req.dlc = 8;
            auto p = codec.decode_param_reply(req);
            if (!p || p->esc_id != ram[8])
                return;
            auto rid = p->rid;
            CanFrame reply{.id = ram[7], .fd = ram[35] >= 5, .brs = ram[35] >= 5, .dlc = 8};
            if (p->opcode == 0x33) {
                set(61, temperature + 2);
                set(62, temperature);
                set(80, position * value(20));
                set(81, position);
                reply.data = codec.encode_param_write(ram[8], rid, ram[rid]).data;
                reply.data[2] = 0x33;
            } else if (enabled)
                return;
            else if (p->opcode == 0xaa) {
                flash = ram;
                reply.data = codec.encode_param_save(ram[8]).data;
            } else {
                auto meta = damiao_param(rid);
                if (!meta->writable || !meta->accepts(p->raw_value))
                    return;
                ram[rid] = p->raw_value;
                if (rid >= 21 && rid <= 23)
                    update_ranges();
                reply.data = f.data; // echo pre-write ESC and reply on pre-write MST
            }
            emit(reply);
        }
        bool control(const CanFrame& f) {
            if (f.id != mode_can_id(ram[8], mode()))
                return false;
            if (f.dlc == 8 && f.data[7] >= 0xfb &&
                std::all_of(f.data.begin(), f.data.begin() + 7, [](auto b) { return b == 255; })) {
                switch (f.data[7]) {
                case 0xfb:
                    fault = 0;
                    break;
                case 0xfc:
                    enabled = !fault;
                    reset_target();
                    break;
                case 0xfd:
                    enabled = false;
                    reset_target();
                    break;
                case 0xfe:
                    position = 0;
                    reset_target();
                    break;
                default:
                    return false;
                }
                return true;
            }
            if (!enabled)
                return false;
            switch (mode()) {
            case Mode::Mit: {
                auto t = codec.decode_command(f);
                if (!t)
                    return false;
                target = *t;
                break;
            }
            case Mode::PosVel: {
                auto t = codec.decode_pos_vel(f);
                if (!t)
                    return false;
                target = {t->p_des, t->v_des};
                break;
            }
            case Mode::Vel: {
                auto t = codec.decode_vel(f);
                if (!t)
                    return false;
                target = {0, t->v_des};
                break;
            }
            case Mode::ForcePos: {
                auto t = codec.decode_force_pos(f);
                if (!t)
                    return false;
                target = {t->p_des, t->v_lim};
                current_limit = t->i_lim_pu;
                break;
            }
            }
            idle = 0;
            return true;
        }
    };
    std::array<Motor, 3> motors_{};
    unsigned hz_;
    double due_{};

public:
    explicit VirtualDamiaoNode(unsigned hz) : hz_(hz) {
        for (unsigned i = 0; i < 3; ++i)
            motors_[i].init(i + 1);
    }
    void advance(double seconds) override {
        for (double remaining = std::min(seconds, .05); remaining > 0; remaining -= .001)
            for (auto& m : motors_)
                m.step(std::min(remaining, .001));
    }
    void disarm() override {
        // The virtual adapter calls disarm when powering down its bus.
        for (auto& m : motors_) {
            m.enabled = false;
            m.fault = 0;
            m.velocity = 0;
            m.ram = m.flash;
            m.update_ranges();
            m.reset_target();
        }
    }
    void set_telemetry_hz(unsigned hz) override {
        hz_ = hz;
        due_ = 0;
    }
    void on_tx(const CanFrame& f, const Emit& emit) override {
        if (f.extended || f.rtr || f.error)
            return;
        for (unsigned i = 0; i < 3; ++i) {
            auto& m = motors_[i];
            if (f.id == 0x7ff)
                m.params(f, emit);
            else if (m.control(f))
                emit(feedback(i + 1));
        }
    }
    CanFrame feedback(uint8_t id) const {
        auto& m = motors_.at(id - 1);
        auto temp = uint8_t(std::clamp(m.temperature, 0., 253.));
        return m.codec.encode_feedback(m.ram[7],
                                       {m.fault ? m.fault : uint8_t(m.enabled), uint8_t(m.ram[8]), m.position,
                                        m.velocity, m.torque, uint8_t(temp + 2), temp},
                                       m.ram[35] >= 5);
    }
    void poll_periodic(double now, const Emit& emit) override {
        if (!hz_ || now < due_)
            return;
        for (unsigned i = 1; i <= 3; ++i)
            emit(feedback(i));
        due_ = now + 1. / hz_;
    }
};
std::unique_ptr<IVirtualBusNode> make_virtual_damiao_node(unsigned hz) {
    return std::make_unique<VirtualDamiaoNode>(hz);
}
CanFrame VirtualCanBus::feedback(uint8_t id) const {
    return static_cast<const VirtualDamiaoNode&>(*nodes_.front()).feedback(id);
}
} // namespace canopy
