#pragma once
#include "canopy/damiao_codec.h"
#include "canopy/device_driver.h"
#include "canopy/virtual_bus_node.h"
#include <variant>
namespace canopy {
struct DamiaoBindConfig {
    DeviceProfile profile = DeviceProfile::dm4310();
    uint32_t tx_id{}, rx_id{};
};
struct DamiaoSetZero {};
using DamiaoCommand = std::variant<DamiaoSetZero, MotorTarget>;
struct DamiaoState {
    std::string name;
    DeviceProfile profile;
    uint32_t tx_id{}, rx_id{};
    bool enabled{};
    std::string disarmed_reason;
    MotorTarget target;
    std::optional<MotorFeedback> telemetry;
};
std::shared_ptr<const IDeviceFamily> make_damiao_family();
std::unique_ptr<IVirtualBusNode> make_virtual_damiao_node(unsigned telemetry_hz = 25);
} // namespace canopy
