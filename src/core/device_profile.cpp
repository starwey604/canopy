#include "canopy/device_profile.h"
#include "dm4310.h"
#include <nlohmann/json.hpp>
#include <cmath>
#include <fstream>

namespace canopy {
using Json = nlohmann::json;
static MotorRanges read_ranges(const Json& j) {
    auto n = [&](const char* key) {
        if (!j.at(key).is_number())
            throw std::invalid_argument(key);
        return j.at(key).get<double>();
    };
    return {n("p_min"), n("p_max"),  n("v_min"),  n("v_max"),  n("t_min"),
            n("t_max"), n("kp_min"), n("kp_max"), n("kd_min"), n("kd_max")};
}
void DeviceProfile::validate() const {
    if (manufacturer.empty() || model.empty() || protocol != "damiao_mit")
        throw std::invalid_argument("Expected a Damiao MIT profile");
    auto check = [](double a, double b, double l, double h) {
        if (!(std::isfinite(b - a) && a <= l && l < h && h <= b))
            throw std::invalid_argument("Invalid range or soft limit");
    };
    auto& r = ranges;
    auto& s = soft_limits;
    check(r.p_min, r.p_max, s.p_min, s.p_max);
    check(r.v_min, r.v_max, s.v_min, s.v_max);
    check(r.t_min, r.t_max, s.t_min, s.t_max);
    check(r.kp_min, r.kp_max, s.kp_min, s.kp_max);
    check(r.kd_min, r.kd_max, s.kd_min, s.kd_max);
    if (r.kp_min < 0 || r.kd_min < 0)
        throw std::invalid_argument("Negative gain");
    auto opcode = [](uint8_t b) { return MotorCommand{255, 255, 255, 255, 255, 255, 255, b}; };
    if (enable != opcode(252) || disable != opcode(253) || set_zero != opcode(254))
        throw std::invalid_argument("Invalid Damiao opcodes");
}
DeviceProfile DeviceProfile::from_json(std::string_view text) {
    auto j = Json::parse(text);
    auto command = [&](const char* key) {
        const auto& a = j.at("commands").at(key);
        if (!a.is_array() || a.size() != 8)
            throw std::invalid_argument(key);
        for (const auto& b : a)
            if (!b.is_number_unsigned() || b > 255)
                throw std::invalid_argument(key);
        return a.get<MotorCommand>();
    };
    DeviceProfile p{j.at("manufacturer"),
                    j.at("model"),
                    j.at("protocol"),
                    read_ranges(j.at("ranges")),
                    read_ranges(j.at("soft_limits")),
                    command("enable"),
                    command("disable"),
                    command("set_zero")};
    p.validate();
    return p;
}
DeviceProfile DeviceProfile::from_file(const std::filesystem::path& path) {
    std::ifstream f(path);
    if (!f)
        throw std::runtime_error("Cannot open profile");
    return from_json(std::string(std::istreambuf_iterator<char>(f), {}));
}
const DeviceProfile& DeviceProfile::dm4310() {
    static const auto profile = from_json(builtin_dm4310);
    return profile;
}
const DeviceProfile& DeviceProfile::damiao_default() {
    static const auto profile = [] {
        auto p = dm4310();
        p.model = "Damiao";
        p.soft_limits = p.ranges;
        p.truncate_mit = true;
        return p;
    }();
    return profile;
}
static DeviceProfile with_ranges(const char* model, double velocity) {
    auto p = DeviceProfile::dm4310();
    p.model = model;
    p.ranges.v_min = -velocity;
    p.ranges.v_max = velocity;
    p.ranges.t_min = -28;
    p.ranges.t_max = 28;
    p.validate();
    return p;
}
const DeviceProfile& DeviceProfile::dm4340() {
    static const auto p = with_ranges("DM4340", 8);
    return p;
}
const DeviceProfile& DeviceProfile::dm4340p() {
    static const auto p = with_ranges("DM4340P", 10);
    return p;
}
} // namespace canopy
