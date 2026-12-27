#pragma once
#include "canopy/device_driver.h"
#include "canopy/lingkong_codec.h"
#include "canopy/virtual_bus_node.h"
#include <optional>
#include <variant>

namespace canopy {
struct LingKongConfig {
    uint32_t control_period_us{5000};
    uint32_t encoder_cpr{65536};
    std::optional<double> manual_gear_ratio{};
    double kt_nm_per_a{};
    int soft_limit_lsb{2000};
};
struct LingKongBindConfig {
    uint8_t node_id{1};
    LingKongSeries series{};
    LingKongProtocol protocol_pref{};
    bool different_ack_id{}, extended{};
    LingKongConfig config{};
};
struct LingKongTarget {
    double value{};           // A (MS: raw power), rad/s or rad, according to mode
    double max_speed_rad_s{}; // 0 selects the unlimited position command
    double output_limit{};    // speed mode: A or MS power; 0 uses device limit
    uint8_t direction{};
};
struct LingKongStepIncrement {
    double delta_rad{}, max_speed_rad_s{};
};
struct LingKongStop {};
struct LingKongClearFaults {};
struct LingKongBrake {
    uint8_t action{0x10};
};
struct LingKongSyncEssentials {};
struct LingKongReadAllParams {};
struct LingKongReadParam {
    uint16_t id{};
};
struct LingKongWriteParam {
    uint16_t id{};
    uint32_t raw{};
    lk::Pid pid{};
};
struct LingKongSaveFlash {};
struct LingKongReadRuntime {
    uint8_t selector{};
};
struct LingKongWriteRuntime {
    lk::Runtime value{};
};
struct LingKongReadEncoder {
    uint8_t selector{};
};
enum class LingKongMaintenance : uint8_t {
    Reboot = 7,
    Align = 0x18,
    SaveZero = 0x19,
    Linearize = 0x1b,
    Realign = 0x20,
    ResetSettings = 0x48,
    ResetEncoder = 0x4a,
    ClearTurns = 0x93,
    ReadSingle = 0x94,
    RamZero = 0x95,
    ReadPhases = 0x9d
};
using LingKongCommand =
    std::variant<LingKongControlMode, LingKongConfig, LingKongTarget, LingKongStepIncrement, LingKongStop,
                 LingKongClearFaults, LingKongBrake, LingKongSyncEssentials, LingKongReadAllParams,
                 LingKongReadParam, LingKongWriteParam, LingKongSaveFlash, LingKongReadRuntime,
                 LingKongWriteRuntime, LingKongReadEncoder, LingKongMaintenance>;

struct LingKongState {
    LingKongBindConfig binding{};
    LingKongProtocol detected_protocol{};
    LingKongControlMode mode{};
    bool enabled{}, verified{}, faulted{}, calibrating{}, rebooting{}, synced{};
    std::string disarmed_reason, fault_text;
    size_t pending{};
    uint8_t last_command{};
    lk::Status last_status{};
    std::string driver_name, motor_name;
    std::array<uint8_t, 20> chip_id{};
    uint16_t hw_version{}, motor_version{}, fw_version{}, device_type{};
    bool brake_supported{}, brake_released{}, spin_direction{};
    double gear_ratio{1}, i_scale_a_per_lsb{};
    double position{}, velocity{}, output{}, torque_nm{};
    double multi_pos_target_rad{}, single_pos_target_rad{}, speed_target_rad_s{}, output_target{};
    double max_speed_rad_s{}, output_limit{};
    uint8_t direction{};
    int64_t multi_angle_001deg{};
    uint32_t single_angle_001deg{};
    bool anchored{}, measured{};
    lk::State1 state1{};
    lk::State2 state2{};
    lk::State3 state3{};
    lk::Encoder encoder{};
    lk::Calibration calibration{};
    std::array<lk::Runtime, 39> runtime{}; // indexed by selector; selector 0 means unread
    std::array<lk::Param, 256> params{};   // ordinary IDs; Type::None means unread
};
inline constexpr std::array<TelemetryChannelMeta, 8> kLingKongTelemetryChannels{{
    {"pos", "位置", "rad", TelemetryGroup::Position, 0x38BDF8FFu},
    {"pos_ref", "目标位置", "rad", TelemetryGroup::Position, 0x38BDF8B8u, true},
    {"vel", "速度", "rad/s", TelemetryGroup::Velocity, 0x34D399FFu},
    {"vel_ref", "目标速度", "rad/s", TelemetryGroup::Velocity, 0x34D399B8u, true},
    {"output", "电流", "A", TelemetryGroup::Current, 0xFB923CFFu},
    {"output_ref", "目标电流", "A", TelemetryGroup::Current, 0xFB923CB8u, true},
    {"bus_voltage", "母线电压", "V", TelemetryGroup::Voltage, 0xC084FCFFu, false, false},
    {"temp", "温度", "°C", TelemetryGroup::Temperature, 0xF472B6FFu, false, false},
}};
std::string lingkong_binding_error(std::span<const DeviceInstanceSnapshot>, const LingKongBindConfig&,
                                   uint64_t skip = 0);
std::shared_ptr<const IDeviceFamily> make_lingkong_family();
class VirtualLingKongBusNode : public IVirtualBusNode {
public:
    virtual bool inject_fault(uint8_t node_id, uint16_t error_mask) = 0;
};
std::unique_ptr<VirtualLingKongBusNode> make_virtual_lingkong_bus_node();
} // namespace canopy
