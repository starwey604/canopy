#pragma once
#include "canopy/cubemars_codec.h"
#include "canopy/device_driver.h"
#include "canopy/virtual_bus_node.h"
#include <array>
#include <optional>
#include <span>
#include <string>
#include <variant>

namespace canopy {

struct CubeMarsConfig {
    uint32_t control_period_us{5000};
    CubeMarsProtocol protocol{CubeMarsProtocol::V4};
    std::optional<CubeMarsLimits> custom_limits{};
};

struct CubeMarsBindConfig {
    uint8_t drive_id{104}; // 0x68 (official AK manual example default)
    CubeMarsModel model{CubeMarsModel::AK40_10};
    CubeMarsConfig config{};
    CubeMarsLimits limits() const { return config.custom_limits.value_or(cm::preset(model).limits); }
};

struct CubeMarsPosSpeed {
    double pos_rad{}, speed_rad_s{6.0}, accel_rad_s2{12.0};
};
struct CubeMarsPosition {
    double pos_rad{};
};
struct CubeMarsVelocity {
    double speed_rad_s{};
};
struct CubeMarsCurrent {
    double iq_a{};
};
struct CubeMarsDuty {
    double duty{};
};
struct CubeMarsBrake {
    double brake_a{};
};
struct CubeMarsSetOrigin {
    bool permanent{};
};
struct CubeMarsQueryState {};
struct CubeMarsSetV3Frame {
    uint16_t mask{}; // bit15: 0x2A 4-byte pos, bit14: single-turn 0..360 deg (writes Flash on V3)
};
struct CubeMarsReadAllParams {};
struct CubeMarsReadParam {
    uint8_t addr{};
};
struct CubeMarsWriteParam {
    uint8_t addr{};
    uint32_t value{};
};
struct CubeMarsSaveParams {};

using CubeMarsCommand =
    std::variant<CubeMarsControlMode, CubeMarsConfig, CubeMarsMit, CubeMarsPosSpeed, CubeMarsPosition,
                 CubeMarsVelocity, CubeMarsCurrent, CubeMarsDuty, CubeMarsBrake, CubeMarsSetOrigin,
                 CubeMarsQueryState, CubeMarsSetV3Frame, CubeMarsReadAllParams, CubeMarsReadParam,
                 CubeMarsWriteParam, CubeMarsSaveParams>;

enum class CubeMarsStatus : uint8_t { Ok, Failed, Timeout };

struct CubeMarsState {
    CubeMarsBindConfig binding{};
    CubeMarsControlMode mode{CubeMarsControlMode::Mit};
    bool enabled{}, faulted{}, anchored{}, measured{}, bus_fd{};
    bool has_2a_pos{}, has_input_current{}, has_motor_temp{}, disable_acked{};
    std::string disarmed_reason, fault_text;
    uint8_t error_code{};
    cm::FeedbackFormat feedback_format{cm::FeedbackFormat::Classic8B};
    size_t pending{};
    CubeMarsStatus last_status{CubeMarsStatus::Ok};
    // V4 CAN parameters indexed by addr (0x00..0x10).
    std::array<std::optional<uint32_t>, 0x11> v4_params{};
    uint16_t v3_frame_mask{};
    // Live telemetry (output shaft SI units + raw ERPM/deg).
    double position_rad{}, position_deg{}, velocity_rad_s{}, speed_erpm{};
    double current_a{}, torque_nm{}, input_current_a{}, driver_temp_c{}, motor_temp_c{};
    // Mode targets.
    CubeMarsMit mit{};
    CubeMarsPosSpeed pos_speed{};
    CubeMarsPosition position_target{};
    CubeMarsVelocity velocity_target{};
    CubeMarsCurrent current_target{};
    CubeMarsDuty duty_target{};
    CubeMarsBrake brake_target{};
};

inline constexpr std::array<TelemetryChannelMeta, 8> kCubeMarsTelemetryChannels{{
    {"pos", "位置", "rad", TelemetryGroup::Position, 0x38BDF8FFu},
    {"pos_ref", "目标位置", "rad", TelemetryGroup::Position, 0x38BDF8B8u, true},
    {"vel", "速度", "rad/s", TelemetryGroup::Velocity, 0x34D399FFu},
    {"vel_ref", "目标速度", "rad/s", TelemetryGroup::Velocity, 0x34D399B8u, true},
    {"torque", "转矩", "N·m", TelemetryGroup::Torque, 0xFB923CFFu},
    {"iq", "Iq 电流", "A", TelemetryGroup::Current, 0xA78BFAFFu, false, false},
    {"iin", "输入电流", "A", TelemetryGroup::Current, 0xFBBF24FFu, false, false},
    {"temp", "驱动温度", "°C", TelemetryGroup::Temperature, 0xF472B6FFu, false, false},
}};

std::string cubemars_binding_error(std::span<const DeviceInstanceSnapshot>, const CubeMarsBindConfig&,
                                   uint64_t skip = 0);
std::shared_ptr<const IDeviceFamily> make_cubemars_family();

class VirtualCubeMarsBusNode : public IVirtualBusNode {
public:
    virtual bool inject_fault(uint8_t drive_id, uint8_t error_code) = 0;
};
std::unique_ptr<VirtualCubeMarsBusNode> make_virtual_cubemars_bus_node();

} // namespace canopy
