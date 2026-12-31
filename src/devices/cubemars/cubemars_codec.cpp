#include "canopy/cubemars_codec.h"
#include <algorithm>
#include <cmath>
#include <numbers>
#include <stdexcept>

namespace canopy::cm {
namespace {
constexpr double kPi = std::numbers::pi;

void put_be16(uint8_t* p, uint16_t v) {
    p[0] = uint8_t(v >> 8);
    p[1] = uint8_t(v);
}
void put_be32(uint8_t* p, uint32_t v) {
    p[0] = uint8_t(v >> 24);
    p[1] = uint8_t(v >> 16);
    p[2] = uint8_t(v >> 8);
    p[3] = uint8_t(v);
}
uint16_t get_be16(const uint8_t* p) {
    return uint16_t((uint16_t(p[0]) << 8) | p[1]);
}
uint32_t get_be32(const uint8_t* p) {
    return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | p[3];
}
CanFrame make_ext(Packet pkt, uint8_t id, uint8_t dlc, bool fd) {
    return CanFrame{.id = ext_id(pkt, id), .extended = true, .fd = fd, .brs = fd, .dlc = dlc};
}
void pack_mit_v3_bytes(uint8_t* out, const CubeMarsMit& m, const CubeMarsLimits& l) {
    const uint16_t p_int = float_to_uint(m.p_des, -l.p_max, l.p_max, 16);
    const uint16_t v_int = float_to_uint(m.v_des, -l.v_max, l.v_max, 12);
    const uint16_t kp_int = float_to_uint(m.kp, 0.0, l.kp_max, 12);
    const uint16_t kd_int = float_to_uint(m.kd, 0.0, l.kd_max, 12);
    const uint16_t t_int = float_to_uint(m.t_ff, -l.t_max, l.t_max, 12);
    out[0] = uint8_t(kp_int >> 4);
    out[1] = uint8_t(((kp_int & 0xFu) << 4) | (kd_int >> 8));
    out[2] = uint8_t(kd_int & 0xFFu);
    out[3] = uint8_t(p_int >> 8);
    out[4] = uint8_t(p_int & 0xFFu);
    out[5] = uint8_t(v_int >> 4);
    out[6] = uint8_t(((v_int & 0xFu) << 4) | (t_int >> 8));
    out[7] = uint8_t(t_int & 0xFFu);
}
} // namespace

V4ParamTable v4_parameters() {
    using enum ParamType;
    return {{
        {0x00, "CAN_ID", "电机 CAN ID", U8, 0, 127, "0–127"},
        {0x01, "CAN_MODE", "CAN 回报模式", U8, 0, 1, "0:周期回报 1:问答模式"},
        {0x02, "CAN_BAUD", "CAN 总线速率", U8, 0, 10, "0:125k 1:250k 2:500k 3:1M 8:2M 9:4M 10:5M"},
        {0x03, "CAN_HZ", "CAN 反馈频率", U32, 1, 2000, "Hz (1–2000)"},
        {0x04, "TIMEOUT", "失控保护超时", U32, 0, 600000, "ms (0=关闭)"},
        {0x05, "CAN_Frame", "CAN 反馈报文位图", U16, 0, 0xFFFF, "b15:0x2A b14:单圈 b1:FD2 b0:FD1"},
        {0x06, "CAN_INDEX", "多电机执行索引", U8, 0, 7, "0–7 (CAN FD 64B)"},
        {0x07, "MSG_ID", "多电机消息 ID", U8, 1, 126, "1–126 (CAN FD 64B)"},
        {0x10, "CANFD_Frame", "CAN FD 自定义反馈位图", U32, 0, 0x7FF, "0x000–0x7FF"},
    }};
}

const V4ParamMeta* v4_parameter(uint8_t addr) {
    static const auto table = v4_parameters();
    auto it = std::ranges::find(table, addr, &V4ParamMeta::addr);
    return it == table.end() ? nullptr : &*it;
}

bool V4ParamMeta::accepts(uint32_t value) const {
    if (value < min || value > max)
        return false;
    if (addr == 0x02)
        return value <= 3 || (value >= 8 && value <= 10);
    return true;
}

double erpm_to_rad_s(double erpm, const CubeMarsLimits& l) {
    double denom = std::max(1.0, double(l.pole_pairs) * l.gear_ratio);
    return erpm / denom * (2.0 * kPi / 60.0);
}

double rad_s_to_erpm(double rad_s, const CubeMarsLimits& l) {
    return rad_s * (60.0 / (2.0 * kPi)) * double(l.pole_pairs) * l.gear_ratio;
}

double deg_to_rad(double deg) {
    return deg * (kPi / 180.0);
}

double rad_to_deg(double rad) {
    return rad * (180.0 / kPi);
}

std::string_view packet_name(Packet pkt) {
    switch (pkt) {
    case Packet::SetDuty: return "占空比";
    case Packet::SetCurrent: return "电流环";
    case Packet::SetBrake: return "电流刹车";
    case Packet::SetRpm: return "速度环";
    case Packet::SetPos: return "位置环";
    case Packet::SetOrigin: return "设置原点";
    case Packet::SetPosSpd: return "位置速度环";
    case Packet::SetMit: return "力控 MIT";
    case Packet::Bootloader: return "引导状态";
    case Packet::Disable: return "电机失能";
    case Packet::Config: return "参数/报文配置";
    case Packet::MultiMit: return "CAN FD 多电机 MIT";
    case Packet::MultiServo: return "CAN FD 多电机伺服";
    case Packet::MultiPosSpd: return "CAN FD 多电机位置速度";
    case Packet::Feedback: return "状态反馈";
    case Packet::FeedbackPos: return "高精度位置反馈";
    case Packet::Startup: return "进入伺服起始帧";
    }
    return {};
}

bool is_known_ext_frame(const CanFrame& f) {
    if (!f.extended || f.error || f.rtr || (f.id >> 16) != 0)
        return false;
    return !packet_name(packet(f)).empty();
}

std::string_view describe_error(uint8_t code) {
    switch (code) {
    case 0: return {};
    case 1: return "电机过温";
    case 2: return "过流故障";
    case 3: return "过压故障";
    case 4: return "欠压故障";
    case 5: return "编码器故障";
    case 6: return "MOS 过温";
    case 7: return "电机堵转";
    case 0x77: return "失能确认";
    default: return "未知故障";
    }
}

uint16_t float_to_uint(double x, double lo, double hi, unsigned bits) {
    const double clamped = std::clamp(x, lo, hi);
    const double span = hi - lo;
    const uint32_t max_int = (1u << bits) - 1u;
    const double scaled = (clamped - lo) * double(max_int) / span;
    return uint16_t(std::clamp<long long>(static_cast<long long>(scaled), 0, max_int));
}

double uint_to_float(uint16_t x, double lo, double hi, unsigned bits) {
    const uint32_t max_int = (1u << bits) - 1u;
    return double(x) * (hi - lo) / double(max_int) + lo;
}

CanFrame duty(uint8_t id, double duty_ratio, bool fd) {
    auto f = make_ext(Packet::SetDuty, id, 4, fd);
    const int32_t raw = int32_t(std::llround(std::clamp(duty_ratio, -1.0, 1.0) * 100000.0));
    put_be32(f.data.data(), uint32_t(raw));
    return f;
}

CanFrame current(uint8_t id, double iq_a, bool fd) {
    auto f = make_ext(Packet::SetCurrent, id, 4, fd);
    const int32_t raw = int32_t(std::llround(std::clamp(iq_a, -60.0, 60.0) * 1000.0));
    put_be32(f.data.data(), uint32_t(raw));
    return f;
}

CanFrame brake(uint8_t id, double brake_a, bool fd) {
    auto f = make_ext(Packet::SetBrake, id, 4, fd);
    const int32_t raw = int32_t(std::llround(std::clamp(brake_a, -60.0, 60.0) * 1000.0));
    put_be32(f.data.data(), uint32_t(raw));
    return f;
}

CanFrame rpm(uint8_t id, double erpm, bool fd) {
    auto f = make_ext(Packet::SetRpm, id, 4, fd);
    const int32_t raw = int32_t(std::llround(std::clamp(erpm, -100000.0, 100000.0)));
    put_be32(f.data.data(), uint32_t(raw));
    return f;
}

CanFrame position_deg(uint8_t id, double deg, bool fd) {
    auto f = make_ext(Packet::SetPos, id, 4, fd);
    const int32_t raw = int32_t(std::llround(std::clamp(deg, -36000.0, 36000.0) * 10000.0));
    put_be32(f.data.data(), uint32_t(raw));
    return f;
}

CanFrame set_origin(uint8_t id, bool permanent, bool fd) {
    auto f = make_ext(Packet::SetOrigin, id, 1, fd);
    f.data[0] = permanent ? 1 : 0;
    return f;
}

CanFrame pos_speed_deg(uint8_t id, double deg, double erpm, double erpm_s2, bool fd) {
    auto f = make_ext(Packet::SetPosSpd, id, 8, fd);
    const int32_t pos_raw = int32_t(std::llround(std::clamp(deg, -36000.0, 36000.0) * 10000.0));
    const int16_t spd_raw = int16_t(std::llround(std::clamp(erpm / 10.0, -32768.0, 32767.0)));
    const int16_t acc_raw = int16_t(std::llround(std::clamp(erpm_s2 / 10.0, -32768.0, 32767.0)));
    put_be32(f.data.data(), uint32_t(pos_raw));
    put_be16(f.data.data() + 4, uint16_t(spd_raw));
    put_be16(f.data.data() + 6, uint16_t(acc_raw));
    return f;
}

CanFrame disable(uint8_t id, bool fd) {
    return make_ext(Packet::Disable, id, 0, fd);
}

CanFrame mit_v3(uint8_t id, const CubeMarsMit& m, const CubeMarsLimits& l, bool fd) {
    auto f = make_ext(Packet::SetMit, id, 8, fd);
    pack_mit_v3_bytes(f.data.data(), m, l);
    return f;
}

CubeMarsMit decode_mit_v3(const CanFrame& f, const CubeMarsLimits& l) {
    const uint16_t kp_int = uint16_t((uint16_t(f.data[0]) << 4) | (f.data[1] >> 4));
    const uint16_t kd_int = uint16_t(((uint16_t(f.data[1]) & 0xFu) << 8) | f.data[2]);
    const uint16_t p_int = uint16_t((uint16_t(f.data[3]) << 8) | f.data[4]);
    const uint16_t v_int = uint16_t((uint16_t(f.data[5]) << 4) | (f.data[6] >> 4));
    const uint16_t t_int = uint16_t(((uint16_t(f.data[6]) & 0xFu) << 8) | f.data[7]);
    return {uint_to_float(p_int, -l.p_max, l.p_max, 16), uint_to_float(v_int, -l.v_max, l.v_max, 12),
            uint_to_float(kp_int, 0.0, l.kp_max, 12), uint_to_float(kd_int, 0.0, l.kd_max, 12),
            uint_to_float(t_int, -l.t_max, l.t_max, 12)};
}

CanFrame mit_v2_special(uint8_t id, V2Special op) {
    CanFrame f{.id = id, .extended = false, .dlc = 8};
    f.data = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, uint8_t(op)};
    return f;
}

CanFrame mit_v2(uint8_t id, const CubeMarsMit& m, const CubeMarsLimits& l) {
    CanFrame f{.id = id, .extended = false, .dlc = 8};
    const uint16_t p_int = float_to_uint(m.p_des, -l.p_max, l.p_max, 16);
    const uint16_t v_int = float_to_uint(m.v_des, -l.v_max, l.v_max, 12);
    const uint16_t kp_int = float_to_uint(m.kp, 0.0, l.kp_max, 12);
    const uint16_t kd_int = float_to_uint(m.kd, 0.0, l.kd_max, 12);
    const uint16_t t_int = float_to_uint(m.t_ff, -l.t_max, l.t_max, 12);
    f.data[0] = uint8_t(p_int >> 8);
    f.data[1] = uint8_t(p_int & 0xFFu);
    f.data[2] = uint8_t(v_int >> 4);
    f.data[3] = uint8_t(((v_int & 0xFu) << 4) | (kp_int >> 8));
    f.data[4] = uint8_t(kp_int & 0xFFu);
    f.data[5] = uint8_t(kd_int >> 4);
    f.data[6] = uint8_t(((kd_int & 0xFu) << 4) | (t_int >> 8));
    f.data[7] = uint8_t(t_int & 0xFFu);
    return f;
}

CubeMarsMit decode_mit_v2(const CanFrame& f, const CubeMarsLimits& l) {
    const uint16_t p_int = uint16_t((uint16_t(f.data[0]) << 8) | f.data[1]);
    const uint16_t v_int = uint16_t((uint16_t(f.data[2]) << 4) | (f.data[3] >> 4));
    const uint16_t kp_int = uint16_t(((uint16_t(f.data[3]) & 0xFu) << 8) | f.data[4]);
    const uint16_t kd_int = uint16_t((uint16_t(f.data[5]) << 4) | (f.data[6] >> 4));
    const uint16_t t_int = uint16_t(((uint16_t(f.data[6]) & 0xFu) << 8) | f.data[7]);
    return {uint_to_float(p_int, -l.p_max, l.p_max, 16), uint_to_float(v_int, -l.v_max, l.v_max, 12),
            uint_to_float(kp_int, 0.0, l.kp_max, 12), uint_to_float(kd_int, 0.0, l.kd_max, 12),
            uint_to_float(t_int, -l.t_max, l.t_max, 12)};
}

CanFrame v3_set_frame(uint8_t id, uint16_t mask) {
    auto f = make_ext(Packet::Config, id, 8, false);
    put_be16(f.data.data() + 6, mask);
    return f;
}

bool is_v3_set_frame(const CanFrame& f) {
    return f.extended && packet(f) == Packet::Config && f.dlc == 8 &&
           std::all_of(f.data.begin(), f.data.begin() + 6, [](uint8_t b) { return b == 0; });
}

CanFrame v4_read_param(uint8_t id, uint8_t addr, bool fd) {
    auto f = make_ext(Packet::Config, id, 8, fd);
    f.data[0] = uint8_t(V4Op::Read);
    f.data[1] = addr;
    return f;
}

CanFrame v4_write_param(uint8_t id, uint8_t addr, uint32_t value, bool fd) {
    auto f = make_ext(Packet::Config, id, 8, fd);
    f.data[0] = uint8_t(V4Op::Write);
    f.data[1] = addr;
    put_be32(f.data.data() + 4, value);
    return f;
}

CanFrame v4_save_params(uint8_t id, bool fd) {
    auto f = make_ext(Packet::Config, id, 8, fd);
    f.data[0] = uint8_t(V4Op::Save);
    return f;
}

bool is_v4_param_frame(const CanFrame& f) {
    if (!f.extended || packet(f) != Packet::Config || f.dlc < 8)
        return false;
    auto op = f.data[0];
    return op == uint8_t(V4Op::Read) || op == uint8_t(V4Op::Write) || op == uint8_t(V4Op::Save);
}

std::optional<V4ParamFrame> decode_v4_param(const CanFrame& f) {
    if (!is_v4_param_frame(f))
        return {};
    auto op = V4Op(f.data[0]);
    uint8_t addr = f.data[1];
    uint32_t val = get_be32(f.data.data() + 4);
    if (auto* meta = v4_parameter(addr)) {
        if (meta->type == ParamType::U8)
            val &= 0xFFu;
        else if (meta->type == ParamType::U16)
            val &= 0xFFFFu;
    }
    return V4ParamFrame{op, addr, val};
}

CanFrame canfd_multi_mit(uint8_t msg_id, const std::array<CubeMarsMit, 8>& slots, const CubeMarsLimits& l) {
    auto f = make_ext(Packet::MultiMit, msg_id, 64, true);
    for (size_t i = 0; i < 8; ++i)
        pack_mit_v3_bytes(f.data.data() + i * 8, slots[i], l);
    return f;
}

CanFrame canfd_multi_servo(uint8_t msg_id, const std::array<MultiServoSlot, 8>& slots) {
    auto f = make_ext(Packet::MultiServo, msg_id, 64, true);
    for (size_t i = 0; i < 8; ++i) {
        auto* p = f.data.data() + i * 8;
        p[0] = uint8_t(slots[i].mode);
        if (slots[i].mode != Packet::Disable)
            put_be32(p + 1, uint32_t(slots[i].raw_value));
    }
    return f;
}

CanFrame canfd_multi_pos_spd(uint8_t msg_id, const std::array<MultiPosSpdSlot, 8>& slots) {
    auto f = make_ext(Packet::MultiPosSpd, msg_id, 64, true);
    for (size_t i = 0; i < 8; ++i) {
        auto* p = f.data.data() + i * 8;
        const int32_t pos_raw = int32_t(std::llround(std::clamp(slots[i].deg, -36000.0, 36000.0) * 10000.0));
        const int16_t spd_raw = int16_t(std::llround(std::clamp(slots[i].erpm / 10.0, -32768.0, 32767.0)));
        const int16_t acc_raw = int16_t(std::llround(std::clamp(slots[i].erpm_s2 / 10.0, -32768.0, 32767.0)));
        put_be32(p, uint32_t(pos_raw));
        put_be16(p + 4, uint16_t(spd_raw));
        put_be16(p + 6, uint16_t(acc_raw));
    }
    return f;
}

CanFrame feedback_29_classic(uint8_t id, double pos_deg, double speed_erpm, double iq_a, int8_t temp_c,
                             uint8_t err, bool fd) {
    auto f = make_ext(Packet::Feedback, id, 8, fd);
    const int16_t p = int16_t(std::llround(std::clamp(pos_deg * 10.0, -32000.0, 32000.0)));
    const int16_t v = int16_t(std::llround(std::clamp(speed_erpm / 10.0, -32000.0, 32000.0)));
    const int16_t c = int16_t(std::llround(std::clamp(iq_a * 100.0, -6000.0, 6000.0)));
    put_be16(f.data.data(), uint16_t(p));
    put_be16(f.data.data() + 2, uint16_t(v));
    put_be16(f.data.data() + 4, uint16_t(c));
    f.data[6] = uint8_t(temp_c);
    f.data[7] = err;
    return f;
}

CanFrame feedback_29_fd1(uint8_t id, double pos_deg, double speed_erpm, double iq_a, double input_a,
                         int8_t drv_temp_c, uint8_t err) {
    auto f = make_ext(Packet::Feedback, id, 12, true);
    const int32_t p = int32_t(std::llround(pos_deg * 100.0));
    const int16_t v = int16_t(std::llround(std::clamp(speed_erpm / 10.0, -32000.0, 32000.0)));
    const int16_t c = int16_t(std::llround(std::clamp(iq_a * 100.0, -6000.0, 6000.0)));
    const int16_t iin = int16_t(std::llround(std::clamp(input_a * 100.0, -6000.0, 6000.0)));
    put_be32(f.data.data(), uint32_t(p));
    put_be16(f.data.data() + 4, uint16_t(v));
    put_be16(f.data.data() + 6, uint16_t(c));
    put_be16(f.data.data() + 8, uint16_t(iin));
    f.data[10] = uint8_t(drv_temp_c);
    f.data[11] = err;
    return f;
}

CanFrame feedback_29_fd2(uint8_t id, double pos_deg, double speed_erpm, double iq_a, int8_t input_a,
                         int8_t motor_temp_c, int8_t drv_temp_c, uint8_t err) {
    auto f = make_ext(Packet::Feedback, id, 12, true);
    const int32_t p = int32_t(std::llround(pos_deg * 100.0));
    const int16_t v = int16_t(std::llround(std::clamp(speed_erpm / 10.0, -32000.0, 32000.0)));
    const int16_t c = int16_t(std::llround(std::clamp(iq_a * 100.0, -6000.0, 6000.0)));
    put_be32(f.data.data(), uint32_t(p));
    put_be16(f.data.data() + 4, uint16_t(v));
    put_be16(f.data.data() + 6, uint16_t(c));
    f.data[8] = uint8_t(input_a);
    f.data[9] = uint8_t(motor_temp_c);
    f.data[10] = uint8_t(drv_temp_c);
    f.data[11] = err;
    return f;
}

CanFrame feedback_2a(uint8_t id, double pos_deg, bool fd) {
    auto f = make_ext(Packet::FeedbackPos, id, 4, fd);
    const int32_t raw = int32_t(std::llround(pos_deg * 100.0));
    put_be32(f.data.data(), uint32_t(raw));
    return f;
}

CanFrame startup_2c(uint8_t id, bool fd) {
    auto f = make_ext(Packet::Startup, id, 4, fd);
    f.data[0] = 0xFA;
    f.data[1] = 0xFB;
    f.data[2] = 0xFC;
    f.data[3] = 0xFD;
    return f;
}

CanFrame mit_v2_reply(uint8_t id, double pos_rad, double vel_rad_s, double torque_nm, int8_t temp_c,
                      uint8_t err, const CubeMarsLimits& l) {
    CanFrame f{.id = id, .extended = false, .dlc = 8};
    const uint16_t p_int = float_to_uint(pos_rad, -l.p_max, l.p_max, 16);
    const uint16_t v_int = float_to_uint(vel_rad_s, -l.v_max, l.v_max, 12);
    const uint16_t t_int = float_to_uint(torque_nm, -l.t_max, l.t_max, 12);
    f.data[0] = id;
    f.data[1] = uint8_t(p_int >> 8);
    f.data[2] = uint8_t(p_int & 0xFFu);
    f.data[3] = uint8_t(v_int >> 4);
    f.data[4] = uint8_t(((v_int & 0xFu) << 4) | (t_int >> 8));
    f.data[5] = uint8_t(t_int & 0xFFu);
    f.data[6] = uint8_t(std::clamp<int>(int(temp_c) + 40, 0, 255));
    f.data[7] = err;
    return f;
}

std::optional<FeedbackData> decode_feedback_29(const CanFrame& f, uint16_t v4_can_frame_mask) {
    if (!f.extended || f.error || f.rtr || (f.id >> 16) != 0 || packet(f) != Packet::Feedback)
        return {};
    if (f.dlc == 8) {
        FeedbackData out{};
        out.position_deg = int16_t(get_be16(f.data.data())) * 0.1;
        out.speed_erpm = int16_t(get_be16(f.data.data() + 2)) * 10.0;
        out.current_a = int16_t(get_be16(f.data.data() + 4)) * 0.01;
        out.driver_temp_c = double(int8_t(f.data[6]));
        out.error_code = f.data[7];
        out.format = FeedbackFormat::Classic8B;
        return out;
    }
    if (f.fd && f.dlc >= 12) {
        FeedbackData out{};
        out.position_deg = int32_t(get_be32(f.data.data())) * 0.01;
        out.speed_erpm = int16_t(get_be16(f.data.data() + 4)) * 10.0;
        out.current_a = int16_t(get_be16(f.data.data() + 6)) * 0.01;
        out.has_input_current = true;
        out.high_res_pos = true;
        if (v4_can_frame_mask & 0x0002u) {
            out.input_current_a = double(int8_t(f.data[8]));
            out.motor_temp_c = double(int8_t(f.data[9]));
            out.has_motor_temp = true;
            out.format = FeedbackFormat::FdPreset2_12B;
        } else {
            out.input_current_a = int16_t(get_be16(f.data.data() + 8)) * 0.01;
            out.format = FeedbackFormat::FdPreset1_12B;
        }
        out.driver_temp_c = double(int8_t(f.data[10]));
        out.error_code = f.data[11];
        return out;
    }
    return {};
}

std::optional<double> decode_feedback_2a_deg(const CanFrame& f) {
    if (!f.extended || f.error || f.rtr || (f.id >> 16) != 0 || packet(f) != Packet::FeedbackPos ||
        f.dlc < 4)
        return {};
    return int32_t(get_be32(f.data.data())) * 0.01;
}

bool is_startup_2c(const CanFrame& f) {
    return f.extended && !f.error && !f.rtr && (f.id >> 16) == 0 && packet(f) == Packet::Startup &&
           f.dlc >= 4 && f.data[0] == 0xFA && f.data[1] == 0xFB && f.data[2] == 0xFC && f.data[3] == 0xFD;
}

std::optional<V2MitReply> decode_mit_v2_reply(const CanFrame& f, const CubeMarsLimits& l) {
    if (f.extended || f.fd || f.error || f.rtr || f.dlc < 8)
        return {};
    const uint16_t p_int = uint16_t((uint16_t(f.data[1]) << 8) | f.data[2]);
    const uint16_t v_int = uint16_t((uint16_t(f.data[3]) << 4) | (f.data[4] >> 4));
    const uint16_t t_int = uint16_t(((uint16_t(f.data[4]) & 0xFu) << 8) | f.data[5]);
    return V2MitReply{f.data[0],
                      uint_to_float(p_int, -l.p_max, l.p_max, 16),
                      uint_to_float(v_int, -l.v_max, l.v_max, 12),
                      uint_to_float(t_int, -l.t_max, l.t_max, 12),
                      double(int(f.data[6]) - 40),
                      f.data[7]};
}

} // namespace canopy::cm
