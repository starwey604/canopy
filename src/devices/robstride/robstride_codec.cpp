#include "canopy/robstride_codec.h"
#include <algorithm>
#include <bit>
#include <cmath>
#include <format>
#include <limits>

namespace canopy::rs {
using enum Comm;
namespace {
constexpr double full = std::numeric_limits<float>::max();
uint16_t be(const CanFrame& f, int i) {
    return uint16_t(f.data[i] << 8 | f.data[i + 1]);
}
void put_be(CanFrame& f, int i, uint16_t x) {
    f.data[i] = x >> 8;
    f.data[i + 1] = x;
}
uint32_t le(const CanFrame& f, int i) {
    uint32_t x = 0;
    for (int j = 0; j < 4; ++j)
        x |= uint32_t(f.data[i + j]) << (8 * j);
    return x;
}
void put_le(CanFrame& f, int i, uint32_t x) {
    for (int j = 0; j < 4; ++j)
        f.data[i + j] = x >> (8 * j);
}
void put_value(CanFrame& f, uint16_t id, double v) {
    auto m = parameter(id);
    if (!m || !std::isfinite(v) || std::abs(v) > full)
        throw std::invalid_argument("Invalid RobStride parameter");
    if (m->type == Type::F32)
        put_le(f, 4, std::bit_cast<uint32_t>(float(v)));
    else if (m->type == Type::I16) {
        if (v < INT16_MIN || v > INT16_MAX || std::trunc(v) != v)
            throw std::invalid_argument("Invalid RobStride integer");
        put_le(f, 4, uint16_t(int16_t(v)));
    } else {
        double max = m->type == Type::U8 ? UINT8_MAX : m->type == Type::U16 ? UINT16_MAX : UINT32_MAX;
        if (v < 0 || v > max || std::trunc(v) != v)
            throw std::invalid_argument("Invalid RobStride integer");
        put_le(f, 4, uint32_t(v));
    }
}
} // namespace

ParamTable parameters(const RobStrideLimits& l) {
    using enum Type;
    return {{
        {0x7005, "run_mode", "运行模式", U8, true, 0, 5},
        {0x7006, "iq_ref", "电流指令", F32, true, -l.i_max, l.i_max, "A"},
        {0x700a, "spd_ref", "速度指令", F32, true, -l.v_max, l.v_max, "rad/s"},
        {0x700b, "limit_torque", "转矩限制", F32, true, 0, l.t_max, "N·m"},
        {0x7010, "cur_kp", "电流环 Kp", F32, true, 0, 100},
        {0x7011, "cur_ki", "电流环 Ki", F32, true, 0, 100},
        {0x7014, "cur_filt_gain", "电流滤波系数", F32, true, 0, 1},
        {0x7016, "loc_ref", "位置指令", F32, true, -full, full, "rad"},
        {0x7017, "limit_spd", "CSP 速度限制", F32, true, 0, l.v_max, "rad/s"},
        {0x7018, "limit_cur", "电流限制", F32, true, 0, l.i_max, "A"},
        {0x7019, "mechPos", "负载端计圈机械角度", F32, false, -full, full, "rad"},
        {0x701a, "iqf", "滤波电流", F32, false, -l.i_max, l.i_max, "A"},
        {0x701b, "mechVel", "负载端转速", F32, false, -l.v_max, l.v_max, "rad/s"},
        {0x701c, "VBUS", "母线电压", F32, false, 0, full, "V"},
        {0x701e, "loc_kp", "位置环 Kp", F32, true, 0, 5000},
        {0x701f, "spd_kp", "速度环 Kp", F32, true, 0, 5000},
        {0x7020, "spd_ki", "速度环 Ki", F32, true, 0, 500},
        {0x7021, "spd_filt_gain", "速度滤波系数", F32, true, 0, 1},
        {0x7022, "acc_rad", "速度模式加速度", F32, true, 0, 1000, "rad/s²"},
        {0x7024, "vel_max", "PP 速度", F32, true, 0, l.v_max, "rad/s"},
        {0x7025, "acc_set", "PP 加速度", F32, true, 0, 1000, "rad/s²"},
        {0x7026, "EPScan_time", "上报周期", U16, true, 0, 200, "1=10ms, +1=+5ms"},
        {0x7028, "canTimeout", "CAN 超时阈值", U32, true, 0, 1000000, "20000=1s"},
        {0x7029, "zero_sta", "零点标志", U8, true, 0, 1, "0:[0,2π), 1:[-π,π)"},
        {0x702b, "add_offset", "零位偏置", F32, true, -full, full, "rad"},
        {0x702c, "alveolous_open", "齿槽补偿开关", U8, true, 0, 1},
        {0x702d, "iq_test", "初始化校准开关", U8, true, 0, 1},
        {0x702e, "dcc_set", "PP 减速度", F32, true, 0, 1000, "rad/s²"},
    }};
}
CyberGearParamTable cybergear_parameters(const RobStrideLimits& l) {
    using enum Type;
    return {{
        {0x7005, "run_mode", "运行模式", U8, true, 0, 3},
        {0x7006, "iq_ref", "电流指令", F32, true, -l.i_max, l.i_max, "A"},
        {0x700a, "spd_ref", "速度指令", F32, true, -l.v_max, l.v_max, "rad/s"},
        {0x700b, "limit_torque", "转矩限制", F32, true, 0, l.t_max, "N·m"},
        {0x7010, "cur_kp", "电流环 Kp", F32, true, 0, 100},
        {0x7011, "cur_ki", "电流环 Ki", F32, true, 0, 100},
        {0x7014, "cur_filt_gain", "电流滤波系数", F32, true, 0, 1},
        {0x7016, "loc_ref", "位置指令", F32, true, -full, full, "rad"},
        {0x7017, "limit_spd", "位置速度限制", F32, true, 0, l.v_max, "rad/s"},
        {0x7018, "limit_cur", "电流限制", F32, true, 0, l.i_max, "A"},
        {0x7019, "mechPos", "负载端计圈机械角度", F32, false, -full, full, "rad"},
        {0x701a, "iqf", "滤波电流", F32, false, -l.i_max, l.i_max, "A"},
        {0x701b, "mechVel", "负载端转速", F32, false, -l.v_max, l.v_max, "rad/s"},
        {0x701c, "VBUS", "母线电压", F32, false, 0, full, "V"},
        {0x701d, "rotation", "负载端圈数", I16, true, INT16_MIN, INT16_MAX, "圈"},
        {0x701e, "loc_kp", "位置环 Kp", F32, true, 0, 5000},
        {0x701f, "spd_kp", "速度环 Kp", F32, true, 0, 5000},
        {0x7020, "spd_ki", "速度环 Ki", F32, true, 0, 500},
    }};
}
const ParamMeta* parameter(uint16_t id) {
    static const auto table = parameters();
    static const auto cg = cybergear_parameters();
    if (auto it = std::ranges::find(table, id, &ParamMeta::index); it != table.end())
        return &*it;
    auto it = std::ranges::find(cg, id, &ParamMeta::index);
    return it == cg.end() ? nullptr : &*it;
}
bool ParamMeta::accepts(double v, bool cybergear) const {
    return writable && v >= min && v <= max && (type == Type::F32 || std::trunc(v) == v) &&
           (index != 0x7005 || valid_mode(uint8_t(v), cybergear));
}
std::string_view command_name(Comm op) {
    switch (op) {
    case GetDeviceId: return "设备 ID";
    case OperationControl: return "运控";
    case Feedback: return "反馈";
    case Enable: return "使能";
    case Stop: return "失能";
    case SetZero: return "机械标零";
    case SetCanId: return "修改 ID";
    case ReadParam: return "读取参数";
    case WriteParam: return "写入参数";
    case FaultReport: return "故障反馈";
    case SaveParams: return "保存参数";
    case SetBaudrate: return "修改波特率";
    case ActiveReport: return "主动上报";
    case SetProtocol: return "修改协议";
    }
    return {};
}
bool valid_frame(const CanFrame& f) {
    return f.extended && !f.fd && !f.brs && !f.error && !f.rtr && f.dlc == 8 && f.id <= 0x1fffffff &&
           !command_name(comm(f)).empty();
}
CanFrame frame(Comm op, uint16_t ex, uint8_t dst) {
    return {.id = (uint32_t(op) << 24) | (uint32_t(ex) << 8) | dst, .extended = true, .dlc = 8};
}
CanFrame request(Comm op, uint8_t host, uint8_t motor, uint8_t arg) {
    auto f = frame(op, op == SetCanId ? (arg << 8) | host : host, motor);
    if (op == Stop)
        f.data[0] = arg;
    if (op == SetZero)
        f.data[0] = 1;
    if (op >= SaveParams) {
        f.data = {1, 2, 3, 4, 5, 6, arg, 0};
        if (op == SaveParams)
            f.data = {1, 2, 3, 4, 5, 6, 7, 8};
    }
    return f;
}
CanFrame version_request(uint8_t host, uint8_t motor) {
    auto f = request(Stop, host, motor);
    f.data[1] = 0xc4;
    return f;
}
CanFrame cybergear_baudrate_request(uint8_t host, uint8_t motor, uint8_t code) {
    auto f = frame(SaveParams, host, motor);
    f.data[0] = code;
    return f;
}
bool is_cybergear_baudrate_request(const CanFrame& f) {
    return comm(f) == SaveParams && !status(f) && f.data[0] >= 1 && f.data[0] <= 4 &&
           std::all_of(f.data.begin() + 1, f.data.begin() + 8, [](auto b) { return !b; });
}
bool is_version(const CanFrame& f) {
    return comm(f) == Comm::Feedback && !f.data[0] && f.data[1] == 0xc4 && f.data[2] == 0x56;
}
bool is_report_request(const CanFrame& f) {
    return comm(f) == ActiveReport && !status(f) && f.data[6] <= 1 &&
           std::equal(f.data.begin(), f.data.begin() + 8,
                      request(ActiveReport, sender(f), target(f), f.data[6]).data.begin());
}
uint16_t index(const CanFrame& f) {
    return f.data[0] | (f.data[1] << 8);
}
double value(const CanFrame& f) {
    auto m = parameter(index(f));
    if (!m)
        return std::numeric_limits<double>::quiet_NaN();
    auto x = le(f, 4);
    switch (m->type) {
    case Type::U8: return uint8_t(x);
    case Type::U16: return uint16_t(x);
    case Type::I16: return int16_t(uint16_t(x));
    case Type::U32: return x;
    case Type::F32: return std::bit_cast<float>(x);
    }
    return {};
}
CanFrame read_param(uint8_t host, uint8_t motor, uint16_t id) {
    auto f = frame(ReadParam, host, motor);
    put_le(f, 0, id);
    return f;
}
CanFrame write_param(uint8_t host, uint8_t motor, uint16_t id, double v) {
    auto f = frame(WriteParam, host, motor);
    put_le(f, 0, id);
    put_value(f, id, v);
    return f;
}
CanFrame param_reply(uint8_t motor, uint8_t host, uint16_t id, std::optional<double> v) {
    auto f = read_param(motor, host, id);
    if (v)
        put_value(f, id, *v);
    else
        f.id |= 1u << 16;
    return f;
}
uint16_t float_to_u16(double x, double lo, double hi) {
    return uint16_t(std::round(std::clamp((x - lo) / (hi - lo), 0., 1.) * 65535.));
}
double u16_to_float(uint16_t x, double lo, double hi) {
    return lo + x * (hi - lo) / 65535.;
}
CanFrame motion(uint8_t motor, const RobStrideMotion& m, const RobStrideLimits& l) {
    auto f = frame(OperationControl, float_to_u16(m.t_ff, -l.t_max, l.t_max), motor);
    put_be(f, 0, float_to_u16(m.p_des, -l.p_max, l.p_max));
    put_be(f, 2, float_to_u16(m.v_des, -l.v_max, l.v_max));
    put_be(f, 4, float_to_u16(m.kp, 0, l.kp_max));
    put_be(f, 6, float_to_u16(m.kd, 0, l.kd_max));
    return f;
}
RobStrideMotion decode_motion(const CanFrame& f, const RobStrideLimits& l) {
    return {u16_to_float(be(f, 0), -l.p_max, l.p_max), u16_to_float(be(f, 2), -l.v_max, l.v_max),
            u16_to_float(be(f, 4), 0, l.kp_max), u16_to_float(be(f, 6), 0, l.kd_max),
            u16_to_float(extra(f), -l.t_max, l.t_max)};
}
CanFrame feedback(Comm op, uint8_t motor, uint8_t host, FeedbackData v, const RobStrideLimits& l) {
    auto f = frame(op, (v.mode_state << 14) | ((v.fault6 & 63) << 8) | motor, host);
    put_be(f, 0, float_to_u16(v.position, -l.p_max, l.p_max));
    put_be(f, 2, float_to_u16(v.velocity, -l.v_max, l.v_max));
    put_be(f, 4, float_to_u16(v.torque, -l.t_max, l.t_max));
    put_be(f, 6, uint16_t(std::round(std::clamp(v.temp_c * 10, 0., 65535.))));
    return f;
}
std::optional<FeedbackData> decode_feedback(const CanFrame& f, const RobStrideLimits& l) {
    if (!valid_frame(f) || (comm(f) != Comm::Feedback && comm(f) != ActiveReport) || is_version(f) ||
        is_report_request(f))
        return {};
    return FeedbackData{u16_to_float(be(f, 0), -l.p_max, l.p_max),
                        u16_to_float(be(f, 2), -l.v_max, l.v_max),
                        u16_to_float(be(f, 4), -l.t_max, l.t_max),
                        be(f, 6) * .1,
                        uint8_t(status(f) >> 6),
                        uint8_t(status(f) & 63)};
}
CanFrame fault_report(uint8_t motor, uint8_t host, Faults x) {
    auto f = frame(FaultReport, motor, host);
    put_le(f, 0, x.fault_mask);
    put_le(f, 4, x.warning_mask);
    return f;
}
Faults decode_faults(const CanFrame& f) {
    return {le(f, 0), le(f, 4)};
}
void describe_faults(std::string& out, uint8_t brief, Faults x) {
    static constexpr std::string_view short_names[]{"欠压",   "驱动/过流", "过温",
                                                    "磁编码", "堵转过载",  "未标定"};
    static constexpr std::string_view names[]{"电机过温",
                                              "驱动芯片故障",
                                              "欠压",
                                              "过压",
                                              "B相过流",
                                              "C相过流",
                                              "",
                                              "编码器未标定",
                                              "硬件识别故障",
                                              "位置初始化故障",
                                              "",
                                              "",
                                              "",
                                              "",
                                              "堵转过载保护",
                                              "",
                                              "A相过流"};
    auto add = [&](std::string_view text) {
        if (!out.empty())
            out += " / ";
        out += text;
    };
    out.clear();
    for (unsigned i = 0; i < std::size(short_names); ++i)
        if (brief & (1u << i))
            add(short_names[i]);
    for (unsigned i = 0; i < 32; ++i)
        if (x.fault_mask & (1u << i)) {
            if (i < std::size(names) && !names[i].empty())
                add(names[i]);
            else {
                add("故障位");
                std::format_to(std::back_inserter(out), "{}", i);
            }
        }
    if (x.warning_mask & 1)
        add("电机过温预警");
}
} // namespace canopy::rs
