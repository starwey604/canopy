#pragma once
#include "canopy/device_driver.h"
#include "canopy/virtual_bus_node.h"
#include <variant>
namespace canopy {
enum class DjiModel { C610_M2006, C620_M3508, GM6020 };
enum class DjiDriveMode { Current, Voltage };
enum class DjiControlMode { Direct, Velocity, Position };
struct DjiBindConfig {
    DjiModel model{};
    uint8_t id{1};
    DjiDriveMode drive{};
    uint32_t control_period_us{1000};
};
struct DjiSpec {
    std::string_view name;
    double gear, kt, amps;
    int raw_current;
};
DjiSpec dji_spec(DjiModel);
TxSlotClaim dji_slot(DjiBindConfig);
uint32_t dji_rx_id(DjiBindConfig);
std::string dji_binding(DjiBindConfig);
std::string_view dji_error(DjiModel, uint8_t);
struct DjiTuning {
    double pos_kp, vel_kp, vel_ki, vel_kd, soft_output_limit;
};
struct DjiSetZero {};
struct DjiTarget {
    double value;
};
using DjiCommand = std::variant<DjiSetZero, DjiControlMode, DjiTarget, DjiTuning>;
struct DjiState {
    DjiBindConfig config;
    DjiTuning tuning;
    DjiControlMode mode{};
    bool measured{};
    uint16_t raw_angle{};
    int16_t rpm{};
    uint8_t temperature{}, error{};
    double position{}, velocity{}, current{}, torque{}, target{}, command{};
};
std::shared_ptr<const IDeviceFamily> make_dji_rm_family();
class VirtualDjiNode : public IVirtualBusNode {
public:
    virtual bool inject_fault(uint32_t rx_id, uint8_t error) = 0;
    virtual bool set_gm_mode(uint8_t id, DjiDriveMode) = 0;
    virtual uint64_t voltage_warnings() const = 0;
};
std::unique_ptr<VirtualDjiNode>
make_virtual_dji_bus_node(unsigned hz = 25, std::vector<DjiBindConfig> configs = {{DjiModel::C610_M2006, 1},
                                                                                  {DjiModel::C620_M3508, 2},
                                                                                  {DjiModel::GM6020, 1}});
} // namespace canopy
