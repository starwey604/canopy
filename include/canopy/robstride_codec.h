#pragma once
#include "canopy/can_types.h"
#include <optional>
#include <span>
#include <string_view>

namespace canopy {
enum class RobStrideModel : uint8_t { EL05, RS00, RS01, RS02, RS03, RS04, RS05, RS06, RS10P, CyberGear };
enum class RobStrideControlMode : uint8_t {
    Motion = 0,
    PositionPP = 1,
    Velocity = 2,
    Current = 3,
    PositionCSP = 5
};
struct RobStrideLimits {
    double p_max{12.57}, v_max{50}, t_max{6}, kp_max{500}, kd_max{5}, i_max{11};
};
struct RobStrideMotion {
    double p_des{}, v_des{}, kp{}, kd{}, t_ff{};
};

namespace rs {
struct Preset {
    std::string_view name;
    RobStrideLimits limits;
    double gear_ratio;
};
inline constexpr std::array<Preset, 10> presets{{
    {"EL05", {}, 9},
    {"RS00", {12.57, 33, 14, 500, 5, 16}, 10},
    {"RS01", {12.57, 44, 17, 500, 5, 23}, 7.75},
    {"RS02", {12.57, 44, 17, 500, 5, 23}, 7.75},
    {"RS03", {12.57, 20, 60, 5000, 100, 43}, 9},
    {"RS04", {12.57, 15, 120, 5000, 100, 90}, 9},
    {"RS05", {12.57, 50, 5.5, 500, 5, 11}, 7.75},
    {"RS06", {12.57, 20, 36, 5000, 100, 43}, 9},
    {"RS10P", {12.57, 15, 42, 5000, 100, 43}, 25},
    {"CyberGear", {12.57, 30, 12, 500, 5, 23}, 7.75},
}};
constexpr const Preset& preset(RobStrideModel m) {
    return presets.at(size_t(m));
}
constexpr bool is_cybergear(RobStrideModel m) {
    return m == RobStrideModel::CyberGear;
}
constexpr bool valid_ids(uint8_t motor, uint8_t host) {
    return motor && motor <= 253 && host <= 253 && motor != host;
}
constexpr bool valid_mode(uint8_t value, bool cybergear = false) {
    return value <= 3 || (!cybergear && value == 5);
}

enum class Comm : uint8_t {
    GetDeviceId = 0,
    OperationControl = 1,
    Feedback = 2,
    Enable = 3,
    Stop = 4,
    SetZero = 6,
    SetCanId = 7,
    ReadParam = 17,
    WriteParam = 18,
    FaultReport = 21,
    SaveParams = 22,
    SetBaudrate = 23,
    ActiveReport = 24,
    SetProtocol = 25
};
constexpr Comm comm(const CanFrame& f) {
    return Comm((f.id >> 24) & 31);
}
constexpr uint16_t extra(const CanFrame& f) {
    return uint16_t(f.id >> 8);
}
constexpr uint8_t sender(const CanFrame& f) {
    return uint8_t(extra(f));
}
constexpr uint8_t target(const CanFrame& f) {
    return uint8_t(f.id);
}
constexpr uint8_t status(const CanFrame& f) {
    return uint8_t(extra(f) >> 8);
}
bool valid_frame(const CanFrame&);
bool is_version(const CanFrame&);
bool is_report_request(const CanFrame&);
bool is_cybergear_baudrate_request(const CanFrame&);
std::string_view command_name(Comm);
CanFrame frame(Comm, uint16_t extra, uint8_t target);
CanFrame request(Comm, uint8_t host, uint8_t motor, uint8_t arg = 0);
CanFrame version_request(uint8_t host, uint8_t motor);
CanFrame cybergear_baudrate_request(uint8_t host, uint8_t motor, uint8_t code);

enum class Type : uint8_t { U8, U16, I16, U32, F32 };
struct ParamMeta {
    uint16_t index;
    std::string_view name, label_zh;
    Type type;
    bool writable;
    double min, max;
    std::string_view unit{};
    bool accepts(double value, bool cybergear = false) const;
};
using ParamTable = std::array<ParamMeta, 28>;
using CyberGearParamTable = std::array<ParamMeta, 18>;
ParamTable parameters(const RobStrideLimits& = {});
CyberGearParamTable cybergear_parameters(const RobStrideLimits& = preset(RobStrideModel::CyberGear).limits);
const ParamMeta* parameter(uint16_t index); // Types are common across RobStride and CyberGear
uint16_t index(const CanFrame&);
double value(const CanFrame&);
CanFrame read_param(uint8_t host, uint8_t motor, uint16_t index);
CanFrame write_param(uint8_t host, uint8_t motor, uint16_t index, double value);
CanFrame param_reply(uint8_t motor, uint8_t host, uint16_t index, std::optional<double> value);

uint16_t float_to_u16(double x, double lo, double hi);
double u16_to_float(uint16_t x, double lo, double hi);
CanFrame motion(uint8_t motor, const RobStrideMotion&, const RobStrideLimits&);
RobStrideMotion decode_motion(const CanFrame&, const RobStrideLimits&);
struct FeedbackData {
    double position{}, velocity{}, torque{}, temp_c{};
    uint8_t mode_state{}, fault6{};
};
CanFrame feedback(Comm, uint8_t motor, uint8_t host, FeedbackData, const RobStrideLimits&);
// Version replies share the feedback identifier but never carry measurements.
std::optional<FeedbackData> decode_feedback(const CanFrame&, const RobStrideLimits&);
struct Faults {
    uint32_t fault_mask{}, warning_mask{};
};
CanFrame fault_report(uint8_t motor, uint8_t host, Faults);
Faults decode_faults(const CanFrame&);
void describe_faults(std::string&, uint8_t fault6, Faults);
} // namespace rs
} // namespace canopy
