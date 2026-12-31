#pragma once
#include "canopy/device_driver.h"
#include "canopy/robstride_codec.h"
#include "canopy/virtual_bus_node.h"
#include <variant>

namespace canopy {
struct RobStrideConfig {
    uint32_t control_period_us{5000};
    std::optional<RobStrideLimits> custom_limits{};
};
struct RobStrideBindConfig {
    uint8_t motor_id{0x7f}, host_id{0xfd};
    RobStrideModel model{};
    RobStrideConfig config{};
    RobStrideLimits limits() const { return config.custom_limits.value_or(rs::preset(model).limits); }
};
struct RobStrideVelocity {
    double v_des{}, limit_cur{1}, acc_rad{20};
};
struct RobStrideCurrent {
    double iq_ref{};
};
struct RobStrideCSP {
    double p_des{}, limit_spd{10};
};
struct RobStridePP {
    double p_des{}, vel_max{10}, acc_set{10}, dcc_set{10};
};
struct RobStrideClearFaults {};
struct RobStrideSetZero {};
struct RobStrideSyncEssentials {};
struct RobStrideReadAllParams {};
struct RobStrideReadParam {
    uint16_t index{};
};
struct RobStrideWriteParam {
    uint16_t index{};
    double value{};
};
struct RobStrideSaveParams {};
struct RobStrideSetCanId {
    uint8_t new_id{};
};
struct RobStrideSetBaudrate {
    uint8_t code{1};
};
struct RobStrideActiveReport {
    bool enable{};
};
struct RobStrideSetProtocol {
    uint8_t proto{};
};
using RobStrideCommand =
    std::variant<RobStrideControlMode, RobStrideConfig, RobStrideMotion, RobStrideVelocity, RobStrideCurrent,
                 RobStrideCSP, RobStridePP, RobStrideClearFaults, RobStrideSetZero, RobStrideSyncEssentials,
                 RobStrideReadAllParams, RobStrideReadParam, RobStrideWriteParam, RobStrideSaveParams,
                 RobStrideSetCanId, RobStrideSetBaudrate, RobStrideActiveReport, RobStrideSetProtocol>;

enum class RobStrideStatus : uint8_t { Ok, Failed, Timeout };
struct RobStrideState {
    RobStrideBindConfig binding{};
    RobStrideControlMode mode{};
    bool enabled{}, faulted{}, synced{}, anchored{}, active_report{};
    std::string disarmed_reason, fault_text, fw_version;
    std::array<uint8_t, 8> uid{};
    size_t pending{};
    uint8_t pending_id{}, mode_state{}, fault6{};
    uint32_t fault_mask_32{}, warning_mask_32{};
    RobStrideStatus last_status{};
    // Indexed by index - 0x7000. Unread entries have no value.
    std::array<std::optional<double>, 0x2f> params{};
    double position{}, velocity{}, torque{}, temp_c{}, vbus{}, iq{};
    RobStrideMotion motion{};
    RobStrideVelocity velocity_target{};
    RobStrideCurrent current{};
    RobStrideCSP csp{};
    RobStridePP pp{};
};
inline constexpr std::array<TelemetryChannelMeta, 8> kRobStrideTelemetryChannels{{
    {"pos", "位置", "rad", TelemetryGroup::Position, 0x38BDF8FFu},
    {"pos_ref", "目标位置", "rad", TelemetryGroup::Position, 0x38BDF8B8u, true},
    {"vel", "速度", "rad/s", TelemetryGroup::Velocity, 0x34D399FFu},
    {"vel_ref", "目标速度", "rad/s", TelemetryGroup::Velocity, 0x34D399B8u, true},
    {"torque", "转矩", "N·m", TelemetryGroup::Torque, 0xFB923CFFu},
    {"torque_ref", "前馈转矩", "N·m", TelemetryGroup::Torque, 0xFB923CB8u, true},
    {"vbus", "母线电压", "V", TelemetryGroup::Voltage, 0xC084FCFFu, false, false},
    {"temp", "温度", "°C", TelemetryGroup::Temperature, 0xF472B6FFu, false, false},
}};
std::string robstride_binding_error(std::span<const DeviceInstanceSnapshot>, const RobStrideBindConfig&,
                                    uint64_t skip = 0);
std::shared_ptr<const IDeviceFamily> make_robstride_family();
std::shared_ptr<const IDeviceFamily> make_cybergear_family();
class VirtualRobStrideBusNode : public IVirtualBusNode {
public:
    virtual bool inject_fault(uint8_t motor_id, uint32_t fault_mask, uint32_t warning_mask) = 0;
};
std::unique_ptr<VirtualRobStrideBusNode> make_virtual_robstride_bus_node();
} // namespace canopy
