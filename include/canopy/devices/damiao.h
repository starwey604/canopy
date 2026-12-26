#pragma once
#include "canopy/damiao_codec.h"
#include "canopy/device_driver.h"
#include "canopy/virtual_bus_node.h"
#include <variant>
namespace canopy {
struct DamiaoBindConfig {
    DeviceProfile profile = DeviceProfile::damiao_default();
    uint32_t tx_id{1}, rx_id{}, control_period_us{};
};
struct DamiaoSetZero {};
struct DamiaoClearError {};
struct DamiaoSwitchMode {
    DamiaoControlMode mode{DamiaoControlMode::Mit};
};
using DamiaoSetControlMode = DamiaoSwitchMode;
struct DamiaoSyncEssentials {};
struct DamiaoReadAllParams {};
struct DamiaoReadDiagnostics {}; // RO live regs 0x3B..0x51
struct DamiaoReadParam {
    uint8_t rid{};
};
struct DamiaoWriteParams {
    struct Entry {
        uint8_t rid{};
        uint32_t raw_value{};
    };
    std::vector<Entry> entries; // drained into fixed ring_ on apply_command (non-1kHz UI command path)
};
struct DamiaoSaveFlash {};
struct DamiaoSetSoftLimits {
    double p_max{}, v_max{}, t_max{};
};

using DamiaoCommand =
    std::variant<DamiaoSetZero,
                 MotorTarget, // kept at index 1 for legacy compatibility
                 DamiaoClearError, DamiaoSwitchMode, DamiaoPosVelTarget, DamiaoVelTarget,
                 DamiaoForcePosTarget, DamiaoSyncEssentials, DamiaoReadAllParams, DamiaoReadDiagnostics,
                 DamiaoReadParam, DamiaoWriteParams, DamiaoSaveFlash, DamiaoSetSoftLimits>;
struct DamiaoAddress {
    uint32_t esc{}, mst{};
    bool claims(uint32_t id) const { return esc && id >= esc && id <= esc + 0x300 && (id - esc) % 256 == 0; }
};
std::string damiao_binding_error(std::span<const DeviceInstanceSnapshot>, DamiaoAddress, uint64_t skip = 0);
struct DamiaoState {
    std::string name;
    DeviceProfile profile;
    uint32_t tx_id{}, rx_id{};
    bool enabled{};
    std::string disarmed_reason;
    MotorTarget target;
    std::optional<MotorFeedback> telemetry;
    DamiaoControlMode mode{DamiaoControlMode::Mit};
    // Reserve intermediate and final addresses until the write batch completes.
    std::array<DamiaoAddress, 2> pending_addresses{};
    bool mode_uncertain{};
    uint64_t connection_epoch{};
    bool mode_synced{}, all_params_loaded{}, fd_mode{};
    uint32_t control_period_us{};
    DamiaoSyncState sync_state{DamiaoSyncState::Unsynced};
    DamiaoPosVelTarget pos_vel_target{0, 2};
    DamiaoVelTarget vel_target{};
    DamiaoForcePosTarget force_pos_target{0, 2, .2};
    std::array<DamiaoParamValue, 0x52> params{};
    DamiaoParamOpStatus param_op{};
    bool has_param(uint8_t rid) const { return rid < params.size() && params[rid].valid; }
    float param_float(uint8_t rid) const { return std::bit_cast<float>(params.at(rid).raw); }
};
inline constexpr std::array<TelemetryChannelMeta, 8> kDamiaoTelemetryChannels{{
    {"pos", "位置", "rad", TelemetryGroup::Position, 0x38BDF8FFu, false, true},
    {"pos_ref", "目标位置", "rad", TelemetryGroup::Position, 0x38BDF8B8u, true, true},
    {"vel", "速度", "rad/s", TelemetryGroup::Velocity, 0x34D399FFu, false, true},
    {"vel_ref", "目标速度", "rad/s", TelemetryGroup::Velocity, 0x34D399B8u, true, true},
    {"torque", "力矩", "N·m", TelemetryGroup::Torque, 0xFB923CFFu, false, true},
    {"torque_ref", "目标力矩", "N·m", TelemetryGroup::Torque, 0xFB923CB8u, true, true},
    {"t_mos", "MOS温度", "°C", TelemetryGroup::Temperature, 0xF472B6FFu, false, false},
    {"t_rotor", "线圈温度", "°C", TelemetryGroup::Temperature, 0xF472B6B8u, true, false},
}};
std::shared_ptr<const IDeviceFamily> make_damiao_family();
std::unique_ptr<IVirtualBusNode> make_virtual_damiao_node(unsigned telemetry_hz = 25);
} // namespace canopy
