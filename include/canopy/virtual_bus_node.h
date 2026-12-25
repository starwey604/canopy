#pragma once
#include "canopy/can_types.h"
#include <functional>
namespace canopy {
// Invoked by the virtual bus owner. emit is valid only during the callback.
class IVirtualBusNode {
public:
    using Emit = std::function<void(const CanFrame&)>;
    virtual ~IVirtualBusNode() = default;
    virtual void advance(double dt_s) = 0;
    virtual void on_tx(const CanFrame&, const Emit&) = 0;
    virtual void poll_periodic(double now_s, const Emit&) = 0;
    virtual void disarm() = 0;
    virtual void set_telemetry_hz(unsigned) {}
};
} // namespace canopy
