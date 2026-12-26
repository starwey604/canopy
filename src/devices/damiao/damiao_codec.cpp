#include "canopy/damiao_codec.h"
#include <algorithm>
#include <cmath>
#include <stdexcept>
namespace canopy {
namespace {
bool valid(const CanFrame& f, uint8_t dlc = 8) {
    return f.dlc == dlc && !f.extended && !f.rtr && !f.error && f.id <= 0x7ff;
}
double limit(double x, double lo, double hi) {
    if (!std::isfinite(x))
        throw std::invalid_argument("Non-finite MIT field");
    return std::clamp(x, lo, hi);
}
unsigned pack(double x, double lo, double hi, unsigned n = 4095) {
    return std::lround((limit(x, lo, hi) - lo) / (hi - lo) * n);
}
double unpack(unsigned x, double lo, double hi, unsigned n = 4095) {
    return lo + (hi - lo) * (double(x) / n);
}
void pair12(uint8_t* p, unsigned a, unsigned b) {
    p[0] = a >> 4;
    p[1] = (a << 4) | (b >> 8);
    p[2] = b;
}
unsigned first(const uint8_t* p) {
    return (p[0] << 4) | (p[1] >> 4);
}
unsigned second(const uint8_t* p) {
    return ((p[1] & 15) << 8) | p[2];
}
} // namespace
bool looks_like_damiao_feedback(const CanFrame& f) {
    auto status = f.data[0] >> 4;
    return valid(f) && f.source == FrameSource::Rx && (f.data[0] & 15) &&
           (status <= 1 || damiao_faulted_status(status)) && f.data[6] <= 150 && f.data[7] <= 150;
}
DamiaoMitCodec::DamiaoMitCodec(DeviceProfile p) : profile_(std::move(p)), requested_(profile_.soft_limits) {
    profile_.validate();
    // A full-scale preset follows the motor; explicit narrower limits stay pinned.
    auto follow = [](double lo, double hi, double& min, double& max) {
        if (lo == min && hi == max) {
            max = std::numeric_limits<double>::max();
            min = -max;
        }
    };
    auto& r = profile_.ranges;
    follow(r.p_min, r.p_max, requested_.p_min, requested_.p_max);
    follow(r.v_min, r.v_max, requested_.v_min, requested_.v_max);
    follow(r.t_min, r.t_max, requested_.t_min, requested_.t_max);
}
MotorTarget DamiaoMitCodec::clamp(MotorTarget m) const {
    auto& s = profile_.soft_limits;
    return {limit(m.p_des, s.p_min, s.p_max), limit(m.v_des, s.v_min, s.v_max),
            limit(m.kp, s.kp_min, s.kp_max), limit(m.kd, s.kd_min, s.kd_max),
            limit(m.t_ff, s.t_min, s.t_max)};
}
CanFrame DamiaoMitCodec::special(uint32_t id, MotorAction a, bool fd) const {
    CanFrame f{.id = id, .fd = fd, .brs = fd, .dlc = 8};
    auto& bytes = a == MotorAction::Enable    ? profile_.enable
                  : a == MotorAction::Disable ? profile_.disable
                                              : profile_.set_zero;
    std::copy(bytes.begin(), bytes.end(), f.data.begin());
    if (a == MotorAction::ClearError)
        f.data[7] = 0xfb;
    return f;
}
CanFrame DamiaoMitCodec::encode_command(uint32_t id, MotorTarget m, bool fd) const {
    auto& r = profile_.ranges;
    CanFrame f{.id = id, .fd = fd, .brs = fd, .dlc = 8};
    auto d = f.data.data();
    auto quantize = [&](double x, double lo, double hi, unsigned n = 4095) {
        if (!profile_.truncate_mit)
            return pack(x, lo, hi, n);
        return unsigned((limit(x, lo, hi) - lo) / (hi - lo) * n);
    };
    auto p = quantize(m.p_des, r.p_min, r.p_max, 65535);
    d[0] = p >> 8;
    d[1] = p;
    pair12(d + 2, quantize(m.v_des, r.v_min, r.v_max), quantize(m.kp, r.kp_min, r.kp_max));
    pair12(d + 5, quantize(m.kd, r.kd_min, r.kd_max), quantize(m.t_ff, r.t_min, r.t_max));
    if (!decode_command(f))
        throw std::invalid_argument("MIT target collides with a reserved opcode");
    return f;
}
std::optional<MotorTarget> DamiaoMitCodec::decode_command(const CanFrame& f) const {
    if (!valid(f))
        return {};
    auto d = f.data.data();
    if (std::all_of(d, d + 7, [](auto x) { return x == 255; }) && d[7] >= 251)
        return {};
    auto& r = profile_.ranges;
    return MotorTarget{unpack(d[0] * 256 + d[1], r.p_min, r.p_max, 65535),
                       unpack(first(d + 2), r.v_min, r.v_max), unpack(second(d + 2), r.kp_min, r.kp_max),
                       unpack(first(d + 5), r.kd_min, r.kd_max), unpack(second(d + 5), r.t_min, r.t_max)};
}
CanFrame DamiaoMitCodec::encode_feedback(uint32_t id, MotorFeedback m, bool fd) const {
    CanFrame f{.id = id, .fd = fd, .brs = fd, .dlc = 8};
    auto d = f.data.data();
    auto& r = profile_.ranges;
    d[0] = (m.status << 4) | (m.motor_id & 15);
    auto p = pack(m.pos, r.p_min, r.p_max, 65535);
    d[1] = p >> 8;
    d[2] = p;
    pair12(d + 3, pack(m.vel, r.v_min, r.v_max), pack(m.torque, r.t_min, r.t_max));
    d[6] = m.t_mos;
    d[7] = m.t_rotor;
    return f;
}
std::optional<MotorFeedback> DamiaoMitCodec::decode_feedback(const CanFrame& f) const {
    if (!valid(f))
        return {};
    auto d = f.data.data();
    auto& r = profile_.ranges;
    return MotorFeedback{uint8_t(d[0] >> 4),
                         uint8_t(d[0] & 15),
                         unpack(d[1] * 256 + d[2], r.p_min, r.p_max, 65535),
                         unpack(first(d + 3), r.v_min, r.v_max),
                         unpack(second(d + 3), r.t_min, r.t_max),
                         d[6],
                         d[7]};
}

void DamiaoMitCodec::set_ranges(double p, double v, double t) {
    auto& r = profile_.ranges;
    auto& s = profile_.soft_limits;
    if (!(p > 0 && v > 0 && t > 0 && std::isfinite(p + v + t)))
        throw std::invalid_argument("Invalid mapping range");
    auto resize = [](double x, double& lo, double& hi, double& a, double& b) {
        lo = -x;
        hi = x;
        a = std::clamp(a, lo, hi);
        b = std::clamp(b, lo, hi);
    };
    s = requested_;
    resize(p, r.p_min, r.p_max, s.p_min, s.p_max);
    resize(v, r.v_min, r.v_max, s.v_min, s.v_max);
    resize(t, r.t_min, r.t_max, s.t_min, s.t_max);
}
namespace {
void put16(uint8_t* d, uint16_t v) {
    d[0] = v;
    d[1] = v >> 8;
}
void put32(uint8_t* d, uint32_t v) {
    put16(d, v);
    put16(d + 2, v >> 16);
}
uint16_t get16(const uint8_t* d) {
    return d[0] | (d[1] << 8);
}
uint32_t get32(const uint8_t* d) {
    return get16(d) | (uint32_t(get16(d + 2)) << 16);
}
float get_float(const uint8_t* d) {
    return std::bit_cast<float>(get32(d));
}
void put_float(uint8_t* d, double v) {
    if (!std::isfinite(v) || std::abs(v) > std::numeric_limits<float>::max())
        throw std::invalid_argument("Invalid Damiao target");
    put32(d, std::bit_cast<uint32_t>(float(v)));
}
CanFrame param(uint32_t esc, uint8_t op, uint8_t rid, uint32_t raw, bool fd) {
    CanFrame f{.id = 0x7ff, .fd = fd, .brs = fd, .dlc = 8};
    put16(f.data.data(), esc);
    f.data[2] = op;
    f.data[3] = rid;
    put32(f.data.data() + 4, raw);
    return f;
}
} // namespace
CanFrame DamiaoMitCodec::encode_pos_vel(uint32_t id, DamiaoPosVelTarget t, bool fd) {
    CanFrame f{.id = id, .fd = fd, .brs = fd, .dlc = 8};
    put_float(f.data.data(), t.p_des);
    put_float(f.data.data() + 4, std::abs(t.v_des));
    return f;
}
CanFrame DamiaoMitCodec::encode_vel(uint32_t id, DamiaoVelTarget t, bool fd) {
    CanFrame f{.id = id, .fd = fd, .brs = fd, .dlc = 4};
    put_float(f.data.data(), t.v_des);
    return f;
}
CanFrame DamiaoMitCodec::encode_force_pos(uint32_t id, DamiaoForcePosTarget t, bool fd) {
    CanFrame f{.id = id, .fd = fd, .brs = fd, .dlc = 8};
    auto d = f.data.data();
    put_float(d, t.p_des);
    put16(d + 4, std::lround(limit(t.v_lim, 0, 100) * 100));
    put16(d + 6, std::lround(limit(t.i_lim_pu, 0, 1) * 10000));
    return f;
}
std::optional<DamiaoPosVelTarget> DamiaoMitCodec::decode_pos_vel(const CanFrame& f) {
    auto d = f.data.data();
    if (!valid(f) || !std::isfinite(get_float(d)) || !std::isfinite(get_float(d + 4)))
        return {};
    return DamiaoPosVelTarget{get_float(d), std::abs(get_float(d + 4))};
}
std::optional<DamiaoVelTarget> DamiaoMitCodec::decode_vel(const CanFrame& f) {
    auto v = get_float(f.data.data());
    if (!valid(f, 4) || !std::isfinite(v))
        return {};
    return DamiaoVelTarget{v};
}
std::optional<DamiaoForcePosTarget> DamiaoMitCodec::decode_force_pos(const CanFrame& f) {
    auto d = f.data.data();
    if (!valid(f) || !std::isfinite(get_float(d)) || get16(d + 4) > 10000 || get16(d + 6) > 10000)
        return {};
    return DamiaoForcePosTarget{get_float(d), get16(d + 4) / 100., get16(d + 6) / 10000.};
}
CanFrame DamiaoMitCodec::encode_param_read(uint32_t esc, uint8_t rid, bool fd) {
    return param(esc, 0x33, rid, 0, fd);
}
CanFrame DamiaoMitCodec::encode_param_write(uint32_t esc, uint8_t rid, uint32_t raw, bool fd) {
    return param(esc, 0x55, rid, raw, fd);
}
CanFrame DamiaoMitCodec::encode_param_save(uint32_t esc, bool fd) {
    return param(esc, 0xaa, 1, 0, fd);
}
std::optional<DamiaoParamReply> DamiaoMitCodec::decode_param_reply(const CanFrame& f) {
    auto d = f.data.data();
    if (d[2] == 0xaa) {
        if (!valid(f, f.dlc) || f.dlc < 4 || f.dlc > (f.fd ? 64 : 8) || d[3] != 1)
            return {};
    } else if (!valid(f) || (d[2] != 0x33 && d[2] != 0x55) || !damiao_param(d[3]))
        return {};
    return DamiaoParamReply{get16(d), d[2], d[3], f.dlc >= 8 ? get32(d + 4) : 0};
}
} // namespace canopy
