#pragma once
#include <array>
#include <bit>
#include <cstdint>
#include <string_view>
#include <limits>
#include <cmath>
namespace canopy {
enum class DamiaoControlMode : uint8_t { Mit = 1, PosVel, Vel, ForcePos };
constexpr uint32_t mode_can_id(uint32_t esc, DamiaoControlMode mode) {
    return esc + (uint32_t(mode) - 1) * 0x100;
}
enum class DamiaoSyncState { Unsynced, Syncing, Synced, TimeoutFallback };
enum class DamiaoParamType { Float, Uint32 };
enum class DamiaoParamGroup { Comm, Control, Protection, PID, ReadOnly };
struct DamiaoParamMeta {
    uint8_t rid;
    std::string_view key, label, unit;
    DamiaoParamType type;
    DamiaoParamGroup group;
    bool writable;
    double min, max;
    bool exclude_min, exclude_max;
    bool accepts(uint32_t raw) const {
        double v = type == DamiaoParamType::Float ? double(std::bit_cast<float>(raw)) : double(raw);
        return std::isfinite(v) && (exclude_min ? v > min : v >= min) && (exclude_max ? v < max : v <= max);
    }
};
// The V1.3 list contains 49 distinct addresses including both encoder positions.
inline constexpr auto kDamiaoParamTable = [] {
    using enum DamiaoParamType;
    using enum DamiaoParamGroup;
    constexpr double fmax = std::numeric_limits<float>::max();
    return std::to_array<DamiaoParamMeta>({
        {0x00, "UV_Value", "低压保护值", "V", Float, Protection, true, 10.0, fmax, true, false},
        {0x01, "KT_Value", "扭矩系数", "N·m/A", Float, Protection, true, 0.0, fmax, false, false},
        {0x02, "OT_Value", "过温保护值", "°C", Float, Protection, true, 80.0, 200.0, false, true},
        {0x03, "OC_Value", "过流保护值", "pu", Float, Protection, true, 0.0, 1.0, true, true},
        {0x04, "ACC", "加速度", "rad/s²", Float, Control, true, 0.0, fmax, true, true},
        {0x05, "DEC", "减速度", "rad/s²", Float, Control, true, -fmax, 0.0, false, true},
        {0x06, "MAX_SPD", "最大速度", "rad/s", Float, Control, true, 0.0, fmax, true, false},
        {0x07, "MST_ID", "反馈 ID (Master ID)", "", Uint32, Comm, true, 0, 0x7FE, false, false},
        {0x08, "ESC_ID", "接收 ID (CAN ID)", "", Uint32, Comm, true, 1, 0x4FE, false, false},
        {0x09, "TIMEOUT", "超时警报时间", "ms", Uint32, Comm, true, 0, UINT32_MAX, false, false},
        {0x0A, "CTRL_MODE", "控制模式", "", Uint32, Control, true, 1, 4, false, false},
        {0x0B, "Damp", "电机粘滞系数", "N·m·s/rad", Float, ReadOnly, false, -fmax, fmax, false, false},
        {0x0C, "Inertia", "电机转动惯量", "kg·m²", Float, ReadOnly, false, -fmax, fmax, false, false},
        {0x0D, "hw_ver", "硬件版本 (保留)", "", Uint32, ReadOnly, false, 0, UINT32_MAX, false, false},
        {0x0E, "sw_ver", "软件版本号", "", Uint32, ReadOnly, false, 0, UINT32_MAX, false, false},
        {0x0F, "SN", "序列号 (保留)", "", Uint32, ReadOnly, false, 0, UINT32_MAX, false, false},
        {0x10, "NPP", "电机极对数", "", Uint32, ReadOnly, false, 0, UINT32_MAX, false, false},
        {0x11, "Rs", "电机相电阻", "Ω", Float, ReadOnly, false, -fmax, fmax, false, false},
        {0x12, "Ls", "电机相电感", "H", Float, ReadOnly, false, -fmax, fmax, false, false},
        {0x13, "Flux", "电机磁链值", "Wb", Float, ReadOnly, false, -fmax, fmax, false, false},
        {0x14, "Gr", "齿轮减速比", "", Float, ReadOnly, false, -fmax, fmax, false, false},
        {0x15, "PMAX", "位置映射范围", "rad", Float, Control, true, 0.0, fmax, true, false},
        {0x16, "VMAX", "速度映射范围", "rad/s", Float, Control, true, 0.0, fmax, true, false},
        {0x17, "TMAX", "扭矩映射范围", "N·m", Float, Control, true, 0.0, fmax, true, false},
        {0x18, "I_BW", "电流环控制带宽", "Hz", Float, PID, true, 100.0, 10000.0, false, false},
        {0x19, "KP_ASR", "速度环 Kp", "", Float, PID, true, 0.0, fmax, false, false},
        {0x1A, "KI_ASR", "速度环 Ki", "", Float, PID, true, 0.0, fmax, false, false},
        {0x1B, "KP_APR", "位置环 Kp", "", Float, PID, true, 0.0, fmax, false, false},
        {0x1C, "KI_APR", "位置环 Ki", "", Float, PID, true, 0.0, fmax, false, false},
        {0x1D, "OV_Value", "过压保护值", "V", Float, Protection, true, 10.0, 100.0, true, false},
        {0x1E, "GREF", "齿轮力矩效率", "ratio", Float, Control, true, 0.0, 1.0, true, false},
        {0x1F, "Deta", "速度环阻尼系数", "", Float, PID, true, 1.0, 30.0, false, false},
        {0x20, "V_BW", "速度环滤波带宽", "Hz", Float, PID, true, 0.0, 500.0, true, true},
        {0x21, "IQ_c1", "电流环增强系数", "", Float, PID, true, 100.0, 10000.0, false, false},
        {0x22, "VL_c1", "速度环增强系数", "", Float, PID, true, 0.0, 10000.0, true, true},
        {0x23, "can_br", "CAN 波特率代码", "", Uint32, Comm, true, 0, 9, false, false},
        {0x24, "sub_ver", "子版本号", "", Uint32, ReadOnly, false, 0, UINT32_MAX, false, false},
        {0x25, "Boot_ver", "Boot 版本号", "", Uint32, ReadOnly, false, 0, UINT32_MAX, false, false},
        {0x37, "dir", "方向", "", Float, ReadOnly, false, -fmax, fmax, false, false},
        {0x38, "m_off", "电机侧角度偏移", "rad", Float, ReadOnly, false, -fmax, fmax, false, false},
        {0x3B, "Imax", "驱动板最大电流", "A", Float, ReadOnly, false, -fmax, fmax, false, false},
        {0x3C, "VBus", "电源电压", "V", Float, ReadOnly, false, -fmax, fmax, false, false},
        {0x3D, "Tpcb", "驱动温度", "°C", Float, ReadOnly, false, -fmax, fmax, false, false},
        {0x3E, "Tmtr", "电机线圈温度", "°C", Float, ReadOnly, false, -fmax, fmax, false, false},
        {0x3F, "I_U_OFF", "U 相电流偏置", "ADC", Float, ReadOnly, false, -fmax, fmax, false, false},
        {0x40, "I_V_OFF", "V 相电流偏置", "ADC", Float, ReadOnly, false, -fmax, fmax, false, false},
        {0x41, "I_W_OFF", "W 相电流偏置", "ADC", Float, ReadOnly, false, -fmax, fmax, false, false},
        {0x50, "p_m", "电机当前位置", "rad", Float, ReadOnly, false, -fmax, fmax, false, false},
        {0x51, "xout", "输出轴位置 (2EC)", "rad", Float, ReadOnly, false, -fmax, fmax, false, false},
    });
}();
constexpr const DamiaoParamMeta* damiao_param(uint8_t rid) {
    for (auto& p : kDamiaoParamTable)
        if (p.rid == rid)
            return &p;
    return nullptr;
}
inline constexpr std::array<std::string_view, 10> kDamiaoBaudrates{
    "125K (CAN 2.0B)", "200K (CAN 2.0B)", "250K (CAN 2.0B)", "500K (CAN 2.0B)", "1M (CAN 2.0B)",
    "2M (CAN FD)",     "2.5M (CAN FD)",   "3.2M (CAN FD)",   "4M (CAN FD)",     "5M (CAN FD)"};
constexpr bool damiao_faulted_status(uint8_t st) {
    return (st >= 3 && st <= 5) || (st >= 8 && st <= 14);
}
constexpr std::string_view damiao_error_text(uint8_t st) {
    switch (st) {
    case 0x0:
        return "失能";
    case 0x1:
        return "使能";
    case 0x3:
        return "输出轴校准异常 (0x3)";
    case 0x4:
        return "传感器输出异常 (0x4)";
    case 0x5:
        return "编码器校准异常 (0x5)";
    case 0x8:
        return "超压 (0x8)";
    case 0x9:
        return "欠压 (0x9)";
    case 0xA:
        return "过电流 (0xA)";
    case 0xB:
        return "MOS 过温 (0xB)";
    case 0xC:
        return "线圈过温 (0xC)";
    case 0xD:
        return "通讯丢失 (0xD)";
    case 0xE:
        return "过载 (0xE)";
    default:
        return "未知状态";
    }
}
struct DamiaoParamOpStatus {
    bool active{};
    uint16_t completed{}, total{}, failed_count{};
    uint8_t current_rid{};
    std::string_view last_error{};
    uint64_t flash_saved_seq{};
};
struct DamiaoParamValue {
    uint32_t raw{}; // bit-exact uint32_t (std::bit_cast<float> when type == Float)
    bool valid{};   // true once read/written from motor
    bool failed{};  // true if last op on this RID timed out
};

} // namespace canopy
