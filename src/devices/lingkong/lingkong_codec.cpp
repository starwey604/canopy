#include "canopy/lingkong_codec.h"
#include <algorithm>
#include <bit>
#include <stdexcept>

namespace canopy::lk {
namespace {
using enum Type;
// V2.40 Appendix A. Bounds are in storage units (not runtime units).
constexpr ParamMeta modern[]{
    {0x00, "driverId", U8, true, 0, 63},
    {0x01, "busType", U8, true, 0, 5},
    {0x02, "differentAckId", U8, true, 0, 1},
    {0x03, "rs485BaudRate", U8, true, 0, 10},
    {0x06, "canBaudRate", U8, true, 0, 4}, // supported by this firmware
    {0x08, "canUseExtended", U8, true, 0, 1},
    {0x1e, "broadcastMode", U8, true, 0, 1},
    {0x1f, "spinDirection", U8, true, 0, 1},
    {0x23, "cspSmoothEnable", U8, true, 0, 1},
    {0x28, "protectMotorTempEnable", U8, true, 0, 3},
    {0x29, "protectDriverTempEnable", U8, true, 0, 3},
    {0x2a, "protectUnderVoltageEnable", U8, true, 0, 3},
    {0x2b, "protectOverVoltageEnable", U8, true, 0, 3},
    {0x2c, "protectBusCurrentEnable", U8, true, 0, 3},
    {0x2d, "protectI2tCurrentEnable", U8, true, 0, 3},
    {0x2e, "protectStallEnable", U8, true, 0, 3},
    {0x2f, "protectLostInputEnable", U8, true, 0, 3},
    {0x37, "protectMotorTemp", S8, true, -55, 125, "°C"},
    {0x38, "protectDriverTemp", S8, true, -55, 125, "°C"},
    {0x39, "protectUnderVoltage", U16, true, 100, 40000, "0.01 V"},
    {0x3a, "protectOverVoltage", U16, true, 100, 40000, "0.01 V"},
    {0x3b, "protectBusCurrent", U16, true, 10, 40000, "0.01 A"},
    {0x3c, "protectBusCurrentTime", U16, true, 0, 60000, "ms"},
    {0x3d, "protectI2tPeakCurrent", U16, true, 10, 40000, "0.01 A"},
    {0x3e, "protectI2tPeakTime", U16, true, 0, 60000, "ms"},
    {0x3f, "protectStallCurrent", U16, true, 10, 40000, "0.01 A"},
    {0x40, "protectStallTime", U16, true, 0, 60000, "ms"},
    {0x41, "protectLostInputTime", U16, true, 0, 60000, "ms"},
    {0x42, "protectInormCurrent", U16, true, 10, 40000, "0.01 A"},
    {0x43, "protectPhaseCurrentHard", U16, true, 10, 40000, "0.01 A"},
    {0xb2, "motorRatedCurrent", U16, true, 10, 40000, "0.01 A"},
    {0x4b, "brakeResEnable", U8, true, 0, 2},
    {0x4c, "brakeResOnVoltage", U16, true, 100, 40000, "0.01 V"},
    {0x4d, "brakeResDeadbandVoltage", U16, true, 0, 1000, "0.01 V"},
    {0x50, "offBrakeEnable", U8, true, 0, 2},
    {0x51, "offBrakeTriggerDutyCycle", U8, true, 0, 100, "%"},
    {0x52, "offBrakeHoldingDutyCycle", U8, true, 0, 100, "%"},
    {0x73, "anglePidKp", U16, true, 0, 2000},
    {0x74, "anglePidKi", U16, true, 0, 2000},
    {0x78, "speedPidKp", U16, true, 0, 2000},
    {0x79, "speedPidKi", U16, true, 0, 2000},
    {0x7d, "currentPidKp", U16, true, 0, 2000},
    {0x7e, "currentPidKi", U16, true, 0, 2000},
    {0x8c, "maxTorque", S16, true, -2000, 2000, "LSB"},
    {0x8e, "maxSpeed", S32, true, -6000000, 6000000, "0.01°/s"},
    {0x90, "maxAngle", S32, true, -2147483647, 2147483647, "°"},
    {0x92, "currentRamp", S32, true, -300000, 300000, "LSB/s"},
    {0x94, "speedRamp", S32, true, -600000, 600000, "°/s²"},
    {0xa0, "uScaleVoltagePerLsb", F32, false, 0, 0, "V/LSB"},
    {0xa2, "ibusScaleCurrentPerLsb", F32, false, 0, 0, "A/LSB"},
    {0xa4, "iScaleCurrentPerLsb", F32, false, 0, 0, "A/LSB"},
    {0xab, "motorPoles", U8, true, 2, 200},
    {0xb9, "vfVoltage", U16, true, 0, 65535},
    {0xbe, "moduleReductionRatioNumerator", U16, false, 1, 65535},
    {0xbf, "moduleReductionRatioDenominator", U16, false, 1, 65535},
    {0xc0, "moduleEncoderNum", U8, false},
    {0xc4, "motorEncoderDirection", U8, false},
    {0xc5, "motorPhaseSequence", U8, false},
    {0xc6, "motorEncoderAlignValue16", U16, false},
    {0xc7, "motorEncoderAlignRatio", S16, false},
    {0xc8, "motorEncoderAlignGoodFlag", U8, false, 0, 1},
    {0xc9, "motorEncoderLinearizeRatio", S16, false},
    {0xca, "motorEncoderLinearizeGoodFlag", U8, false, 0, 1},
    {0xcb, "motorEncoderLinearizeEnable", U8, true, 0, 1},
    {0xcc, "motorEncoderOffset", U32, false},
    {0xd9, "encoderRelateValue16", U16, false},
    {0xda, "encoderRelateValueFlag", U8, false, 0, 1},
    {0xdb, "secondEncoderOffset", U32, false},
};
static_assert(std::size(modern) == 68);
constexpr ParamMeta legacy[]{
    {0x0a, "driverId", U8, true, 0, 32},
    {0x0b, "busType", U8, true, 0, 2},
    {0x0c, "rs485Baud", U8, true, 0, 10},
    {0x0d, "canBaud", U8, true, 0, 4},
    {0xe0, "maxPower", S16, true, 0, 2000},
    {0xe2, "maxSpeed", S32, true, 0, 600000, "0.01°/s"},
    {0xe4, "maxAngle", S32, true, 0, 2147483647, "0.01°"},
    {0xea, "currentRamp", S16, true, 0, 30000, "LSB/s"},
    {0xec, "speedRamp", S32, true, 0, 600000, "°/s²"},
    {0xa0, "anglePid", Type::Pid, true, 0, 2000},
    {0xa4, "speedPid", Type::Pid, true, 0, 2000},
    {0xa8, "currentPid", Type::Pid, true, 0, 2000},
};
constexpr auto product = [] {
    std::array<ParamMeta, 29> p{};
    p[0] = {0xe000, "deviceType", U16, false};
    for (uint16_t i = 0; i < 10; ++i) {
        p[1 + i] = {uint16_t(0xe010 + i), "driverName", U32, false};
        p[11 + i] = {uint16_t(0xe020 + i), "motorName", U32, false};
        if (i < 5)
            p[21 + i] = {uint16_t(0xe030 + i), "chipId", U32, false};
    }
    p[26] = {0xe040, "hwVersion", U16, false};
    p[27] = {0xe041, "motorVersion", U16, false};
    p[28] = {0xe042, "fwVersion", U16, false};
    return p;
}();
uint32_t narrow(Type type, uint32_t raw) {
    if (type == U8 || type == S8)
        return uint8_t(raw);
    if (type == U16 || type == S16)
        return uint16_t(raw);
    return raw;
}
void put_pid(CanFrame& f, lk::Pid p) {
    put16(f, 2, p.kp);
    put16(f, 4, p.ki);
    put16(f, 6, p.kd);
}
lk::Pid get_pid(const CanFrame& f) {
    return {u16(f, 2), u16(f, 4), u16(f, 6)};
}
} // namespace

std::span<const ParamMeta> parameters(Protocol p) {
    if (p == Protocol::V240)
        return modern;
    if (p == Protocol::V236)
        return legacy;
    return {};
}
std::span<const ParamMeta> product_info() {
    return product;
}
const ParamMeta* parameter(Protocol p, uint16_t id) {
    auto table = p == Protocol::V240 && id >= 0xe000 ? product_info() : parameters(p);
    auto i = std::ranges::find(table, id, &ParamMeta::id);
    return i == table.end() ? nullptr : &*i;
}
double Param::value() const {
    switch (type) {
    case Type::S8:
        return int8_t(uint8_t(raw));
    case Type::S16:
        return int16_t(uint16_t(raw));
    case Type::S32:
        return int32_t(raw);
    case Type::F32:
        return std::bit_cast<float>(raw);
    default:
        return narrow(type, raw);
    }
}
bool Param::in_range(const ParamMeta& m, bool ms) const {
    if (type == Type::Pid)
        return std::max({pid.kp, pid.ki, pid.kd}) <= m.max;
    // Accept either the wire width or its sign extension, never truncate a bad write.
    if (raw != narrow(type, raw) && (type == Type::U8 || type == Type::U16 || int32_t(raw) != value()))
        return false;
    return value() >= m.min && value() <= m.max && !(ms && id == 0xe0 && value() > 850);
}
std::string_view fault_name(Protocol p, unsigned bit) {
    constexpr std::string_view labels[]{"欠压",        "过压",     "驱动过温", "电机过温",
                                        "母线过流",    "I²t",      "堵转",     "输入丢失",
                                        "短路/硬过流", "电流偏置", "编码器",   "Flash 参数"};
    if (p == Protocol::V236) {
        if (bit == 4)
            return "电机过流";
        if (bit == 5)
            return "短路";
        if (bit >= 8)
            return {};
    }
    return bit < std::size(labels) ? labels[bit] : std::string_view{};
}
bool valid_frame(const CanFrame& f) {
    return !f.fd && !f.brs && !f.rtr && !f.error && f.dlc == 8 &&
           ((f.id > 0x140 && f.id <= 0x17f) || (f.id > 0x180 && f.id <= 0x1bf));
}
bool state2_command(uint8_t op) {
    return op == 0x9c || (op >= 0xa0 && op <= 0xa8);
}
std::string_view command_name(uint8_t op) {
    static constexpr auto names = [] {
        std::array<std::string_view, 256> n{};
        n[7] = "重启";
        n[0x18] = "编码器对齐";
        n[0x19] = "保存零偏";
        n[0x1b] = "线性化";
        n[0x20] = "双编码器关联";
        n[0x40] = "读取参数";
        n[0x42] = "写入参数";
        n[0x44] = "保存参数";
        n[0x48] = "恢复设置";
        n[0x4a] = "恢复编码器";
        n[0x80] = "关闭";
        n[0x81] = "停止";
        n[0x88] = "开启";
        n[0x8c] = "抱闸";
        n[0x90] = "编码器";
        n[0x92] = "多圈角度";
        n[0x93] = "清除多圈";
        n[0x94] = "单圈角度";
        n[0x95] = "临时零点";
        n[0x9a] = "状态 1";
        n[0x9b] = "清除故障";
        n[0x9c] = "状态 2";
        n[0x9d] = "三相电流";
        n[0xa0] = "开环功率";
        n[0xa1] = "电流";
        n[0xa2] = "速度";
        n[0xa3] = n[0xa4] = "多圈位置";
        n[0xa5] = n[0xa6] = "单圈位置";
        n[0xa7] = n[0xa8] = "增量位置";
        n[0xc0] = "读取运行参数";
        n[0xc1] = "写入运行参数";
        return n;
    }();
    return names[op];
}
uint16_t u16(const CanFrame& f, unsigned i) {
    return f.data[i] | (f.data[i + 1] << 8);
}
uint32_t u32(const CanFrame& f, unsigned i) {
    return u16(f, i) | (uint32_t(u16(f, i + 2)) << 16);
}
void put16(CanFrame& f, unsigned i, uint16_t v) {
    f.data[i] = uint8_t(v);
    f.data[i + 1] = uint8_t(v >> 8);
}
void put32(CanFrame& f, unsigned i, uint32_t v) {
    put16(f, i, v);
    put16(f, i + 2, v >> 16);
}
int64_t multi_angle(const CanFrame& f) {
    int64_t v = int8_t(f.data[7]);
    for (int i = 6; i >= 1; --i)
        v = v * 256 + f.data[i];
    return v;
}
State1 state1(const CanFrame& f, Protocol p) {
    auto b = f.data[6];
    bool old = p == Protocol::V236;
    return {int8_t(f.data[1]), u16(f, 2) * .01, int16_t(u16(f, 4)) * .01,
            old ? (b == 0 ? MotorState::On : MotorState::Off) : MotorState(b >> 4),
            uint16_t((old ? 0 : (b & 15) << 8) | f.data[7])};
}
State2 state2(const CanFrame& f) {
    return {int8_t(f.data[1]), int16_t(u16(f, 2)), int16_t(u16(f, 4)), u16(f, 6)};
}
State3 state3(const CanFrame& f) {
    return {int8_t(f.data[1]), int16_t(u16(f, 2)), int16_t(u16(f, 4)), int16_t(u16(f, 6))};
}
Encoder encoder(const CanFrame& f, Protocol p) {
    if (p == Protocol::V236)
        return {u16(f, 2), u16(f, 4), u16(f, 6)};
    return f.data[1] ? Encoder{0, u32(f, 4)} : Encoder{u32(f, 4)};
}
Calibration calibration(const CanFrame& f, Protocol p) {
    auto& d = f.data;
    if (p == Protocol::V236)
        return {uint8_t((d[7] >> 4) & 1), u32(f, 1), u16(f, 5), bool(d[7] & 1)};
    if (d[0] == 0x20)
        return {0, u16(f, 4), 0, d[6] == 1};
    return {d[1], u16(f, 2), int16_t(u16(f, 4)), d[6] == 1, d[1] == 2 && d[2] == 2};
}
Param decode_param(const CanFrame& f, Protocol p) {
    auto& d = f.data;
    if (p == Protocol::V240) {
        auto type = Type(d[1] & 15);
        return {u16(f, 2), narrow(type, u32(f, 4)), {}, type, Status(d[1] >> 4)};
    }
    if (d[0] == 0x44)
        return {.status = d[1] == 5 && d[2] == 1 ? Status::Ok : Status::SaveFail};
    uint16_t id = d[1] == 5 ? d[2] : d[1];
    auto m = parameter(p, id);
    if (!m || (m->type == Type::Pid) != (d[1] != 5))
        return {.status = Status::Format};
    if (m->type == Type::Pid)
        return {id, 0, get_pid(f), Type::Pid};
    return {id, narrow(m->type, u32(f, 4)), {}, m->type};
}
Runtime decode_runtime(const CanFrame& f) {
    auto sel = f.data[1];
    if (sel >= 10 && sel <= 12)
        return {sel, 0, get_pid(f)};
    return {sel, sel == 30 ? int16_t(u16(f, 4)) : int32_t(u32(f, 4))};
}
CanFrame request(uint8_t op, Protocol p, uint8_t selector) {
    CanFrame f{.dlc = 8, .data = {op}};
    if (op == 0x8c || (op == 0x90 && p == Protocol::V240))
        f.data[1] = selector;
    if (p == Protocol::V236) {
        if (op == 0x44)
            put16(f, 1, 0xfa05);
        return f;
    }
    std::string_view password;
    switch (op) {
    case 7:
        password = "REBOOT_";
        break;
    case 0x18:
        password = "ALIGN__";
        break;
    case 0x1b:
        password = "LINEAR_";
        break;
    case 0x20:
        password = "REALIGN";
        break;
    case 0x48:
        password = "RESET_S";
        break;
    case 0x4a:
        password = "RESET_E";
        break;
    case 0x44:
        password = "SAVE";
        break;
    default:
        return f;
    }
    std::ranges::copy(password, f.data.begin() + 8 - password.size());
    return f;
}
CanFrame motion(uint8_t op, int64_t target, int limit, uint8_t direction) {
    auto f = request(op);
    if (op == 0xa0 || op == 0xa1) {
        int64_t cap = op == 0xa0 ? 850 : 2048;
        put16(f, 4, std::clamp(target, -cap, cap));
        return f;
    }
    if (op == 0xa5 || op == 0xa6)
        f.data[1] = direction & 1;
    if (op == 0xa2 || op == 0xa4 || op == 0xa6 || op == 0xa8)
        put16(f, 2, limit);
    put32(f, 4, target);
    return f;
}
CanFrame runtime(Runtime r, bool write) {
    auto f = request(write ? 0xc1 : 0xc0);
    f.data[1] = r.selector;
    if (write) {
        if (r.selector <= 12)
            put_pid(f, r.pid);
        else if (r.selector == 30)
            put16(f, 4, r.limit);
        else
            put32(f, 4, r.limit);
    }
    return f;
}
CanFrame param(Protocol p, Param v, bool write) {
    auto m = parameter(p, v.id);
    if (!m)
        throw std::invalid_argument("Unknown LingKong parameter");
    auto f = request(write ? 0x42 : 0x40);
    if (m->type == Type::Pid) {
        f.data[1] = v.id;
        if (write)
            put_pid(f, v.pid);
    } else {
        f.data[1] = p == Protocol::V236 ? 5 : uint8_t(m->type);
        put16(f, 2, v.id);
        if (write)
            put32(f, 4, narrow(m->type, v.raw));
    }
    return f;
}
CanFrame broadcast(uint32_t id, std::array<int16_t, 4> slots) {
    CanFrame f{.id = id, .dlc = 8};
    for (unsigned i = 0; i < 4; ++i)
        put16(f, i * 2, slots[i]);
    return f;
}
} // namespace canopy::lk
