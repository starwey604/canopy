#pragma once
#include <array>
#include <cstdint>
#include <filesystem>
#include <string_view>
#include <string>

namespace canopy {
struct MotorRanges {
    double p_min, p_max, v_min, v_max, t_min, t_max, kp_min, kp_max, kd_min, kd_max;
};
using MotorCommand = std::array<uint8_t, 8>;
struct DeviceProfile {
    std::string manufacturer, model, protocol;
    MotorRanges ranges{}, soft_limits{};
    MotorCommand enable{}, disable{}, set_zero{};
    bool truncate_mit{}; // V1.3 command quantization; legacy presets round to nearest.
    static const DeviceProfile& damiao_default();
    void validate() const;
    static DeviceProfile from_json(std::string_view);
    static DeviceProfile from_file(const std::filesystem::path&);
    static const DeviceProfile& dm4340();
    static const DeviceProfile& dm4340p();
    static const DeviceProfile& dm4310();
};
} // namespace canopy
