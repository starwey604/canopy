#pragma once
#include "canopy/can_types.h"
#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace canopy {

enum class CubeMarsProtocol : uint8_t {
    V3 = 0, // AK 3.0 extended frames: servo 0x00..0x06, MIT 0x08, disable 0x0F, V3 frame cfg 0x10
    V4 = 1, // V4 CAN FD superset: adds 0x10 param R/W/save, CAN FD 12B feedback, 64B multi-motor 0x21..0x23
    V2 = 2, // AK 2.0 legacy: servo extended 0x00..0x06 + classic 11-bit standard-frame MIT
};

enum class CubeMarsModel : uint8_t {
    AK40_10 = 0,
    AK45_10,
    AK45_36,
    AK60_6,
    AK60_39,
    AK70_9,
    AK80_8,
    AK80_9,
    AK10_9,
    AKE60_8,
    AKE80_8,
    AKE90_8,
    AKH70_16,
    AKH70_48,
};

enum class CubeMarsControlMode : uint8_t {
    Mit = 0,
    PosSpeed = 1,
    Position = 2,
    Velocity = 3,
    Current = 4,
    Duty = 5,
    Brake = 6,
};

struct CubeMarsLimits {
    double p_max{12.56}, v_max{45.0}, t_max{5.0}, kp_max{500.0}, kd_max{5.0}, i_max{20.0};
    double kt{0.4894};
    double gear_ratio{10.0};
    uint8_t pole_pairs{14};
};

struct CubeMarsMit {
    double p_des{}, v_des{}, kp{}, kd{}, t_ff{};
};

namespace cm {

struct Preset {
    std::string_view name;
    uint16_t kv;
    CubeMarsLimits limits;
};

// Official V4 / V3.2 manual parameter ranges (AK V4 manual p.31 & pole-pair specs).
inline constexpr std::array<Preset, 14> presets{{
    {"AK40-10", 170, {12.56, 45.0, 5.0, 500.0, 5.0, 20.0, 0.4894, 10.0, 14}},
    {"AK45-10", 75, {12.56, 20.0, 8.0, 500.0, 5.0, 20.0, 1.1286, 10.0, 14}},
    {"AK45-36", 80, {12.56, 6.0, 34.0, 500.0, 5.0, 20.0, 3.9790, 36.0, 14}},
    {"AK60-6", 80, {12.56, 60.0, 12.0, 500.0, 5.0, 30.0, 0.5994, 6.0, 14}},
    {"AK60-39", 80, {12.56, 10.0, 80.0, 500.0, 5.0, 30.0, 3.4616, 39.0, 14}},
    {"AK70-9", 60, {12.56, 30.0, 32.0, 500.0, 5.0, 60.0, 1.0621, 9.0, 21}},
    {"AK80-8", 60, {12.56, 38.0, 32.0, 500.0, 5.0, 60.0, 1.0569, 8.0, 21}},
    {"AK80-9", 100, {12.56, 65.0, 25.0, 500.0, 5.0, 60.0, 0.7044, 9.0, 21}},
    {"AK10-9", 60, {12.56, 28.0, 54.0, 500.0, 5.0, 60.0, 1.3137, 9.0, 21}},
    {"AKE60-8", 80, {12.56, 40.0, 15.0, 500.0, 5.0, 30.0, 0.7382, 8.0, 14}},
    {"AKE80-8", 30, {12.56, 20.0, 35.0, 500.0, 5.0, 60.0, 1.7909, 8.0, 21}},
    {"AKE90-8", 35, {12.56, 20.0, 200.0, 500.0, 5.0, 90.0, 1.8265, 8.0, 21}},
    {"AKH70-16", 41, {12.56, 13.0, 110.0, 500.0, 5.0, 60.0, 2.8334, 16.0, 21}},
    {"AKH70-48", 41, {12.56, 5.0, 280.0, 500.0, 5.0, 60.0, 8.8123, 48.0, 21}},
}};

constexpr const Preset& preset(CubeMarsModel m) {
    return presets.at(size_t(m));
}
constexpr bool valid_id(uint8_t id) {
    return id >= 1 && id <= 255;
}
constexpr std::string_view protocol_name(CubeMarsProtocol p) {
    switch (p) {
    case CubeMarsProtocol::V3: return "V3";
    case CubeMarsProtocol::V4: return "V4 CAN FD";
    case CubeMarsProtocol::V2: return "V2";
    }
    return {};
}

// Extended CAN Control Mode / Function IDs (bits [28..8] in 29-bit ID).
enum class Packet : uint8_t {
    SetDuty = 0x00,
    SetCurrent = 0x01,
    SetBrake = 0x02,
    SetRpm = 0x03,
    SetPos = 0x04,
    SetOrigin = 0x05,
    SetPosSpd = 0x06,
    SetMit = 0x08,
    Bootloader = 0x09,
    Disable = 0x0F,
    Config = 0x10,        // V3: feedback frame mask (Flash); V4: 0xA0/0xA1/0xAA param R/W/Save
    MultiMit = 0x21,      // V4 CAN FD 64B multi-motor MIT
    MultiServo = 0x22,    // V4 CAN FD 64B multi-motor servo
    MultiPosSpd = 0x23,   // V4 CAN FD 64B multi-motor pos-spd
    Feedback = 0x29,      // Status feedback (8B classic or 12B V4 CAN FD preset)
    FeedbackPos = 0x2A,   // Optional 4B high-res position feedback (0.01 deg)
    Startup = 0x2C,       // Servo startup frame: FA FB FC FD
};

enum class V4Op : uint8_t {
    Read = 0xA0,
    Write = 0xA1,
    Save = 0xAA,
};

enum class ParamType : uint8_t { U8, U16, U32 };

struct V4ParamMeta {
    uint8_t addr;
    std::string_view name, label_zh;
    ParamType type;
    uint32_t min, max;
    std::string_view hint{};
    bool accepts(uint32_t value) const;
};

using V4ParamTable = std::array<V4ParamMeta, 9>;
V4ParamTable v4_parameters();
const V4ParamMeta* v4_parameter(uint8_t addr);

constexpr uint32_t ext_id(Packet pkt, uint8_t drive_id) {
    return (uint32_t(pkt) << 8) | drive_id;
}
constexpr Packet packet(const CanFrame& f) {
    return Packet((f.id >> 8) & 0xFFu);
}
constexpr uint8_t drive_id(const CanFrame& f) {
    return uint8_t(f.id & 0xFFu);
}

// Output-shaft unit conversions (ERPM <-> rad/s, deg <-> rad).
double erpm_to_rad_s(double erpm, const CubeMarsLimits& l);
double rad_s_to_erpm(double rad_s, const CubeMarsLimits& l);
double deg_to_rad(double deg);
double rad_to_deg(double rad);

bool is_known_ext_frame(const CanFrame& f);
std::string_view packet_name(Packet pkt);
std::string_view describe_error(uint8_t code);

// Bit packing matching CubeMars V4 / V3 / V2 official manuals.
uint16_t float_to_uint(double x, double lo, double hi, unsigned bits);
double uint_to_float(uint16_t x, double lo, double hi, unsigned bits);

// Servo extended frames (shared across V2/V3/V4).
CanFrame duty(uint8_t id, double duty_ratio, bool fd = false);
CanFrame current(uint8_t id, double iq_a, bool fd = false);
CanFrame brake(uint8_t id, double brake_a, bool fd = false);
CanFrame rpm(uint8_t id, double erpm, bool fd = false);
CanFrame position_deg(uint8_t id, double deg, bool fd = false);
CanFrame set_origin(uint8_t id, bool permanent, bool fd = false);
CanFrame pos_speed_deg(uint8_t id, double deg, double erpm, double erpm_s2, bool fd = false);
CanFrame disable(uint8_t id, bool fd = false); // V3/V4 Control mode 0x0F, DLC = 0

// V3 / V4 extended MIT (Control mode 0x08: Kp -> Kd -> P -> V -> T).
CanFrame mit_v3(uint8_t id, const CubeMarsMit& m, const CubeMarsLimits& l, bool fd = false);
CubeMarsMit decode_mit_v3(const CanFrame& f, const CubeMarsLimits& l);

// V2 legacy standard-frame MIT (11-bit ID: P -> V -> Kp -> Kd -> T).
enum class V2Special : uint8_t { Enter = 0xFC, Exit = 0xFD, Zero = 0xFE };
CanFrame mit_v2_special(uint8_t id, V2Special op);
CanFrame mit_v2(uint8_t id, const CubeMarsMit& m, const CubeMarsLimits& l);
CubeMarsMit decode_mit_v2(const CanFrame& f, const CubeMarsLimits& l);

// V3 feedback frame configuration (0x10, writes Flash directly: bit15=0x2A, bit14=single-turn).
CanFrame v3_set_frame(uint8_t id, uint16_t mask);
bool is_v3_set_frame(const CanFrame& f);

// V4 CAN parameter protocol (0x10, 0xA0 read / 0xA1 write RAM / 0xAA save Flash).
CanFrame v4_read_param(uint8_t id, uint8_t addr, bool fd = false);
CanFrame v4_write_param(uint8_t id, uint8_t addr, uint32_t value, bool fd = false);
CanFrame v4_save_params(uint8_t id, bool fd = false);
bool is_v4_param_frame(const CanFrame& f);
struct V4ParamFrame {
    V4Op op{};
    uint8_t addr{};
    uint32_t value{};
};
std::optional<V4ParamFrame> decode_v4_param(const CanFrame& f);

// V4 CAN FD 64-byte multi-motor control frames (0x21 / 0x22 / 0x23, 8 slots x 8 bytes).
struct MultiServoSlot {
    Packet mode{Packet::Disable}; // 0x00..0x04 or 0x0F
    int32_t raw_value{};
};
struct MultiPosSpdSlot {
    double deg{}, erpm{}, erpm_s2{};
};
CanFrame canfd_multi_mit(uint8_t msg_id, const std::array<CubeMarsMit, 8>& slots, const CubeMarsLimits& l);
CanFrame canfd_multi_servo(uint8_t msg_id, const std::array<MultiServoSlot, 8>& slots);
CanFrame canfd_multi_pos_spd(uint8_t msg_id, const std::array<MultiPosSpdSlot, 8>& slots);

// Feedback frames.
enum class FeedbackFormat : uint8_t { Classic8B = 0, FdPreset1_12B = 1, FdPreset2_12B = 2, V2Mit = 3 };
struct FeedbackData {
    double position_deg{};
    double speed_erpm{};
    double current_a{};
    double input_current_a{};
    double driver_temp_c{};
    double motor_temp_c{};
    uint8_t error_code{};       // 0=ok, 1..7=fault, 0x77=disable ACK
    bool has_input_current{};
    bool has_motor_temp{};
    bool high_res_pos{};        // true if 4-byte 0.01 deg pos
    FeedbackFormat format{FeedbackFormat::Classic8B};
};

CanFrame feedback_29_classic(uint8_t id, double pos_deg, double speed_erpm, double iq_a, int8_t temp_c,
                             uint8_t err, bool fd = false);
CanFrame feedback_29_fd1(uint8_t id, double pos_deg, double speed_erpm, double iq_a, double input_a,
                         int8_t drv_temp_c, uint8_t err);
CanFrame feedback_29_fd2(uint8_t id, double pos_deg, double speed_erpm, double iq_a, int8_t input_a,
                         int8_t motor_temp_c, int8_t drv_temp_c, uint8_t err);
CanFrame feedback_2a(uint8_t id, double pos_deg, bool fd = false);
CanFrame startup_2c(uint8_t id, bool fd = false);
CanFrame mit_v2_reply(uint8_t id, double pos_rad, double vel_rad_s, double torque_nm, int8_t temp_c,
                      uint8_t err, const CubeMarsLimits& l);

std::optional<FeedbackData> decode_feedback_29(const CanFrame& f, uint16_t v4_can_frame_mask = 0);
std::optional<double> decode_feedback_2a_deg(const CanFrame& f);
bool is_startup_2c(const CanFrame& f);

struct V2MitReply {
    uint8_t motor_id{};
    double position_rad{}, velocity_rad_s{}, torque_nm{}, temp_c{};
    uint8_t error_code{};
};
std::optional<V2MitReply> decode_mit_v2_reply(const CanFrame& f, const CubeMarsLimits& l);

} // namespace cm
} // namespace canopy
