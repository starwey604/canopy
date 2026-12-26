#pragma once
#include "canopy/device_profile.h"
#include "canopy/can_types.h"
#include "canopy/damiao_params.h"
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
enum class MotorAction { Enable, Disable, SetZero, ClearError };
struct DamiaoPosVelTarget {
    double p_des{}, v_des{};
};
struct DamiaoVelTarget {
    double v_des{};
};
struct DamiaoForcePosTarget {
    double p_des{}, v_lim{}, i_lim_pu{};
};

struct DamiaoParamReply {
    uint32_t esc_id;
    uint8_t opcode, rid;
    uint32_t raw_value;
};
bool looks_like_damiao_feedback(const CanFrame&);
class DamiaoMitCodec {
public:
    explicit DamiaoMitCodec(DeviceProfile profile = DeviceProfile::dm4310());
    void set_ranges(double pmax, double vmax, double tmax);
    void set_soft_limits(MotorRanges limits) { requested_ = profile_.soft_limits = limits; }
    const MotorRanges& ranges() const { return profile_.ranges; }
    const MotorRanges& soft_limits() const { return profile_.soft_limits; }
    // Like encode_command, mode encoders take the final wire CAN ID.
    static CanFrame encode_pos_vel(uint32_t id, DamiaoPosVelTarget, bool fd_tx = false);
    static CanFrame encode_vel(uint32_t id, DamiaoVelTarget, bool fd_tx = false);
    static CanFrame encode_force_pos(uint32_t id, DamiaoForcePosTarget, bool fd_tx = false);
    static std::optional<DamiaoPosVelTarget> decode_pos_vel(const CanFrame&);
    static std::optional<DamiaoVelTarget> decode_vel(const CanFrame&);
    static std::optional<DamiaoForcePosTarget> decode_force_pos(const CanFrame&);
    static CanFrame encode_param_read(uint32_t esc, uint8_t rid, bool fd_tx = false);
    static CanFrame encode_param_write(uint32_t esc, uint8_t rid, uint32_t raw, bool fd_tx = false);
    static CanFrame encode_param_save(uint32_t esc, bool fd_tx = false);
    static std::optional<DamiaoParamReply> decode_param_reply(const CanFrame&);
    MotorTarget clamp(MotorTarget) const;
    CanFrame encode_command(uint32_t id, MotorTarget, bool fd_tx = false) const;
    std::optional<MotorTarget> decode_command(const CanFrame&) const;
    CanFrame special(uint32_t id, MotorAction, bool fd_tx = false) const;
    std::optional<MotorFeedback> decode_feedback(const CanFrame&) const;
    CanFrame encode_feedback(uint32_t id, MotorFeedback, bool fd_tx = false) const;

private:
    DeviceProfile profile_;
    MotorRanges requested_; // independent of temporary reductions in the wire mapping
};
} // namespace canopy
