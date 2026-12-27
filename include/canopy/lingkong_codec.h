#pragma once
#include "canopy/can_types.h"
#include <span>
#include <string_view>

namespace canopy {
enum class LingKongSeries : uint8_t { MfMhf, Mg, Ms };
enum class LingKongProtocol : uint8_t { Auto, V236, V240 };
enum class LingKongControlMode : uint8_t { TorqueOrPower, Speed, MultiPos, SinglePos, Increment };

namespace lk {
using Protocol = LingKongProtocol;
enum class Type : uint8_t { None, U8, S8, U16, S16, U32, S32, F32, Pid };
enum class Status : uint8_t {
    Ok,
    Format,
    NotFound,
    TypeMismatch,
    ReadOnly,
    OutOfRange,
    SaveFail,
    Busy,
    Failed,
    Timeout
};
enum class MotorState : uint8_t { Init, Error, Off, On, Calibration };
struct ParamMeta {
    uint16_t id;
    std::string_view name;
    Type type;
    bool writable;
    double min{}, max{};
    std::string_view unit{};
};
std::span<const ParamMeta> parameters(Protocol);
std::span<const ParamMeta> product_info();
const ParamMeta* parameter(Protocol, uint16_t id);
struct Pid {
    uint16_t kp{}, ki{}, kd{};
    bool operator==(const Pid&) const = default;
};
struct Param {
    uint16_t id{};
    uint32_t raw{};
    Pid pid{}; // V2.36 grouped parameters
    Type type{};
    Status status{};
    double value() const;
    bool in_range(const ParamMeta&, bool ms) const;
};
inline constexpr std::array<uint8_t, 8> selectors{10, 11, 12, 30, 32, 34, 36, 38};
struct Runtime {
    uint8_t selector{};
    int32_t limit{};
    Pid pid{};
};
struct State1 {
    int8_t temperature{};
    double voltage{}, current{};
    MotorState state{};
    uint16_t errors{};
};
struct State2 {
    int8_t temperature{};
    int16_t output{}, speed_dps{};
    uint16_t encoder{};
};
struct State3 {
    int8_t temperature{};
    int16_t ia{}, ib{}, ic{};
};
struct Encoder {
    uint32_t corrected{}, raw{}, offset{};
};
struct Calibration {
    uint8_t phase_seq{};
    uint32_t value{};
    int32_t ratio{};
    bool done{}, busy{};
};

bool valid_frame(const CanFrame&);
std::string_view command_name(uint8_t);
inline bool known_command(uint8_t op) {
    return !command_name(op).empty();
}
bool state2_command(uint8_t);
std::string_view fault_name(Protocol, unsigned bit);
uint16_t u16(const CanFrame&, unsigned offset);
uint32_t u32(const CanFrame&, unsigned offset);
void put16(CanFrame&, unsigned offset, uint16_t);
void put32(CanFrame&, unsigned offset, uint32_t);
int64_t multi_angle(const CanFrame&);
State1 state1(const CanFrame&, Protocol);
State2 state2(const CanFrame&);
State3 state3(const CanFrame&);
Encoder encoder(const CanFrame&, Protocol);
Calibration calibration(const CanFrame&, Protocol);
Param decode_param(const CanFrame&, Protocol);
Runtime decode_runtime(const CanFrame&);

// Payload builders leave addressing to the binding (except broadcast).
CanFrame request(uint8_t op, Protocol protocol = Protocol::V240, uint8_t selector = 0);
CanFrame motion(uint8_t op, int64_t target, int limit = 0, uint8_t direction = 0);
CanFrame runtime(Runtime, bool write);
CanFrame param(Protocol, Param, bool write);
CanFrame broadcast(uint32_t id, std::array<int16_t, 4> slots);
} // namespace lk
} // namespace canopy
