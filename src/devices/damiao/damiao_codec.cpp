#include "canopy/damiao_codec.h"
#include <algorithm>
#include <cmath>
#include <stdexcept>
namespace canopy {
namespace {
bool classic(const CanFrame& f) {
    return f.dlc == 8 && !f.extended && !f.fd && !f.rtr && !f.error && f.id <= 0x7ff;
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
unsigned first(const uint8_t* p) { return (p[0] << 4) | (p[1] >> 4); }
unsigned second(const uint8_t* p) { return ((p[1] & 15) << 8) | p[2]; }
} // namespace
bool looks_like_damiao_feedback(const CanFrame& f) {
    auto status = f.data[0] >> 4;
    return classic(f) && f.source == FrameSource::Rx && (f.data[0] & 15) &&
           (status <= 1 || (status >= 8 && status <= 14)) && f.data[6] <= 150 && f.data[7] <= 150;
}
DamiaoMitCodec::DamiaoMitCodec(DeviceProfile p) : profile_(std::move(p)) { profile_.validate(); }
MotorTarget DamiaoMitCodec::clamp(MotorTarget m) const {
    auto& s = profile_.soft_limits;
    return {limit(m.p_des, s.p_min, s.p_max), limit(m.v_des, s.v_min, s.v_max),
            limit(m.kp, s.kp_min, s.kp_max), limit(m.kd, s.kd_min, s.kd_max),
            limit(m.t_ff, s.t_min, s.t_max)};
}
CanFrame DamiaoMitCodec::special(uint32_t id, MotorAction a) const {
    CanFrame f{.id = id, .dlc = 8};
    auto& bytes = a == MotorAction::Enable    ? profile_.enable
                  : a == MotorAction::Disable ? profile_.disable
                                              : profile_.set_zero;
    std::copy(bytes.begin(), bytes.end(), f.data.begin());
    return f;
}
CanFrame DamiaoMitCodec::encode_command(uint32_t id, MotorTarget m) const {
    auto& r = profile_.ranges;
    CanFrame f{.id = id, .dlc = 8};
    auto d = f.data.data();
    auto p = pack(m.p_des, r.p_min, r.p_max, 65535);
    d[0] = p >> 8;
    d[1] = p;
    pair12(d + 2, pack(m.v_des, r.v_min, r.v_max), pack(m.kp, r.kp_min, r.kp_max));
    pair12(d + 5, pack(m.kd, r.kd_min, r.kd_max), pack(m.t_ff, r.t_min, r.t_max));
    if (!decode_command(f))
        throw std::invalid_argument("MIT target collides with a reserved opcode");
    return f;
}
std::optional<MotorTarget> DamiaoMitCodec::decode_command(const CanFrame& f) const {
    if (!classic(f))
        return {};
    auto d = f.data.data();
    if (std::all_of(d, d + 7, [](auto x) { return x == 255; }) && d[7] >= 252)
        return {};
    auto& r = profile_.ranges;
    return MotorTarget{unpack(d[0] * 256 + d[1], r.p_min, r.p_max, 65535),
                       unpack(first(d + 2), r.v_min, r.v_max), unpack(second(d + 2), r.kp_min, r.kp_max),
                       unpack(first(d + 5), r.kd_min, r.kd_max), unpack(second(d + 5), r.t_min, r.t_max)};
}
CanFrame DamiaoMitCodec::encode_feedback(uint32_t id, MotorFeedback m) const {
    CanFrame f{.id = id, .dlc = 8};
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
    if (!classic(f))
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
} // namespace canopy
