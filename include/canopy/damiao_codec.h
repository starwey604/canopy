#pragma once
#include "canopy/device_profile.h"
#include "canopy/can_types.h"
#include <optional>
namespace canopy {
struct MotorTarget {
    double p_des{}, v_des{}, kp{}, kd{}, t_ff{};
};
struct MotorFeedback {
    uint8_t status{}, motor_id{};
    double pos{}, vel{}, torque{};
    uint8_t t_mos{}, t_rotor{};
};
enum class MotorAction { Enable, Disable, SetZero };
bool looks_like_damiao_feedback(const CanFrame&);
class DamiaoMitCodec {
public:
    explicit DamiaoMitCodec(DeviceProfile profile = DeviceProfile::dm4310());
    MotorTarget clamp(MotorTarget) const;
    CanFrame encode_command(uint32_t id, MotorTarget) const;
    std::optional<MotorTarget> decode_command(const CanFrame&) const;
    CanFrame special(uint32_t id, MotorAction) const;
    std::optional<MotorFeedback> decode_feedback(const CanFrame&) const;
    CanFrame encode_feedback(uint32_t id, MotorFeedback) const;

private:
    DeviceProfile profile_;
};
} // namespace canopy
