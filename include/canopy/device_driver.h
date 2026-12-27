#pragma once
#include "canopy/can_types.h"
#include "canopy/telemetry.h"
#include <any>
#include <functional>
#include <memory>
#include <span>
#include <string_view>
#include <vector>

namespace canopy {
struct TxSlotClaim {
    uint32_t can_id{};
    uint8_t offset{}, length{};
};
constexpr bool slots_overlap(const TxSlotClaim& a, const TxSlotClaim& b) {
    return a.can_id == b.can_id && a.length && b.length && a.offset < b.offset + b.length &&
           b.offset < a.offset + a.length;
}

// One composition cycle. Immediate frames retain submission order; shared frames
// follow in first-use order. A failed flush never carries stale output forward.
class TxBusContext {
public:
    using Sender = std::function<bool(std::span<const CanFrame>)>;
    explicit TxBusContext(Sender send) : send_(std::move(send)) {}
    // A full immediate buffer is delivered before appending another frame.
    bool send_immediate(const CanFrame&);
    bool stage_shared_slot(uint32_t can_id, uint8_t offset, std::span<const uint8_t>);
    // For void tick/disarm callbacks: deliver staged frames, but report a
    // missing contribution to the owner at flush, without throwing on tick.
    void stage_required_slot(uint32_t id, uint8_t offset, std::span<const uint8_t> bytes) {
        if (!stage_shared_slot(id, offset, bytes))
            incomplete_ = true;
    }
    bool flush();
    bool has_shared_frame(uint32_t id) const {
        for (auto& s : shared_)
            if (s.active && s.can_id == id)
                return true;
        return false;
    }

private:
    struct StagedFrame {
        uint32_t can_id{};
        std::array<uint8_t, 8> data{};
        uint8_t dlc{};
        bool active{};
    };
    std::array<StagedFrame, 16> shared_{};
    std::array<CanFrame, 48> batch_{}; // 32 immediate + 16 composed
    size_t count_{};
    bool incomplete_{};
    Sender send_;
};

struct DiscoveryCandidate {
    std::string family_id, key, label, default_name, model;
    uint32_t rx_id{};
    bool ambiguous{};
    std::shared_ptr<const void> bind_config;
    bool bound{}; // Set by the session when publishing; matching runs on the driver owner.
};
struct DeviceInstanceSnapshot {
    uint64_t instance_id{};
    std::string family_id, model, name, binding_summary;
    bool enabled{}, faulted{};
    std::string disarmed_reason, fault_text;
    std::shared_ptr<const void> state;
    std::shared_ptr<const TelemetryStream> telemetry;
    std::vector<TxSlotClaim> claimed_tx_slots;
    std::vector<uint32_t> claimed_rx_ids{};
};

// All callbacks are serialized on the session worker. RX and tick should
// reuse existing storage; immutable state is copied only for publication.
class IDeviceDriver {
public:
    virtual ~IDeviceDriver() = default;
    virtual std::string_view family_id() const noexcept = 0;
    virtual std::string_view model() const noexcept = 0;
    virtual std::string_view name() const noexcept = 0;
    virtual std::string binding_summary() const = 0;
    virtual std::span<const TxSlotClaim> claimed_tx_slots() const noexcept = 0;
    // Exclusive feedback identifiers, for families that cannot demultiplex a shared RX ID.
    virtual std::span<const uint32_t> claimed_rx_ids() const noexcept { return {}; }
    virtual bool enabled() const noexcept = 0;
    virtual bool faulted() const noexcept = 0;
    virtual std::string_view disarmed_reason() const noexcept = 0;
    virtual std::string_view fault_text() const noexcept = 0;
    // Zero requests no timer. All drivers receive ticks at the fastest requested rate.
    virtual uint32_t desired_tick_us() const noexcept { return 0; }
    // Return true on a match, replacing the summary; leave it untouched otherwise.
    virtual bool on_rx_frame(const CanFrame&, std::string&) = 0;
    virtual void tick(double, TxBusContext&) {}
    // Preserve sibling commands when a single-slot disable flushes outside a control cycle.
    virtual void restage_shared(TxBusContext&) const {}
    virtual bool set_enabled(bool, TxBusContext&) = 0;
    // Clear armed state and stage safe outputs even if already idle when forced.
    virtual void disarm(std::string_view reason, bool force_emit_safe, TxBusContext&) = 0;
    virtual void on_disconnect() = 0;
    virtual void configure_bus(bool /*fd*/) {}
    virtual void on_reconnect() {}
    virtual bool apply_command(const std::any&, TxBusContext&) = 0;
    virtual std::shared_ptr<const TelemetryStream> telemetry_stream() const noexcept { return nullptr; }
    virtual std::shared_ptr<const void> snapshot() const = 0;
};

class IDeviceFamily {
public:
    virtual ~IDeviceFamily() = default;
    virtual std::string_view family_id() const noexcept = 0;
    virtual std::string_view display_name() const noexcept = 0;
    // config contains a typed manual config or the candidate's erased bind_config.
    virtual std::unique_ptr<IDeviceDriver> create(std::string name, const std::any& config) const = 0;
    // Append new candidates only. Check persistent entries before allocating.
    virtual void probe_rx(const CanFrame&, std::vector<DiscoveryCandidate>&) const = 0;
    virtual bool matches_candidate(const IDeviceDriver&, const DiscoveryCandidate&) const = 0;
    virtual std::string decode_frame_detail(const CanFrame&) const { return {}; }
    virtual bool decode_frame_summary(const CanFrame&, std::string&) const { return false; }
};
class DeviceRegistry {
public:
    void register_family(std::shared_ptr<const IDeviceFamily>);
    const IDeviceFamily* find(std::string_view) const;
    const auto& families() const { return families_; }
    void probe_rx(const CanFrame&, std::vector<DiscoveryCandidate>&) const;
    std::string decode_frame_detail(const CanFrame&) const;
    bool decode_frame_summary(const CanFrame&, std::string&) const;

private:
    std::vector<std::shared_ptr<const IDeviceFamily>> families_;
};
const DeviceRegistry& default_device_registry();
} // namespace canopy
