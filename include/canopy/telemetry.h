#pragma once
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string_view>

namespace canopy {

inline constexpr size_t kMaxTelemetryChannels = 10;
inline constexpr size_t kTelemetryRingCapacity = 32768; // 2^15: ~32.77 s @ 1 kHz
inline constexpr size_t kTelemetryGuardSlots = 512;     // ~512 ms overwrite guard band
static_assert((kTelemetryRingCapacity & (kTelemetryRingCapacity - 1)) == 0,
              "Ring capacity must be a power of two");

enum class TelemetryGroup : uint8_t {
    Position = 0,
    Velocity = 1,
    Torque = 2,
    Current = 3,
    Voltage = 4,
    Temperature = 5,
    Other = 6,
};

enum TelemetryFlags : uint8_t {
    kTelemetryEnabled = 1u << 0,
    kTelemetryFaulted = 1u << 1,
};

struct TelemetryChannelMeta {
    std::string_view key{};            // Machine key: "pos", "pos_ref", ...
    std::string_view label{};          // Display label: "位置", "目标位置", ...
    std::string_view unit{};           // Physical unit: "rad", "rad/s", "N·m", "A", "V", "°C"
    TelemetryGroup group{TelemetryGroup::Other};
    uint32_t color_rgba{0x47CBB7FFu};  // 0xRRGGBBAA
    bool dashed{false};                // true for *_ref / setpoint curves
    bool default_visible{true};        // initial legend toggle state
};

struct TelemetrySample {
    uint64_t timestamp_us{};
    std::array<float, kMaxTelemetryChannels> values{};
    uint16_t valid_mask{};
    uint8_t flags{};
    uint8_t mode{};

    void set(size_t ch, float v) noexcept {
        if (ch >= kMaxTelemetryChannels)
            return;
        values[ch] = v;
        if (std::isfinite(v))
            valid_mask = static_cast<uint16_t>(valid_mask | (1u << ch));
        else
            valid_mask = static_cast<uint16_t>(valid_mask & ~(1u << ch));
    }

    constexpr bool has(size_t ch) const noexcept {
        return ch < kMaxTelemetryChannels && (valid_mask & (1u << ch)) != 0;
    }
};

inline uint64_t telemetry_now_us() noexcept {
    using namespace std::chrono;
    return static_cast<uint64_t>(
        duration_cast<microseconds>(steady_clock::now().time_since_epoch()).count());
}

// Single-writer (1 kHz worker), multi-reader (60 Hz UI / tests) overwrite-oldest
// lock-free ring buffer. Allocated once in ctor (~2.0 MiB); 0 heap allocations on
// push() and read_window(). All concurrent accesses use atomics (100% TSan-clean).
class TelemetryStream {
public:
    // Metadata strings must outlive the stream; timestamps must be nondecreasing between clears.
    explicit TelemetryStream(std::span<const TelemetryChannelMeta> channels);
    ~TelemetryStream() = default;

    TelemetryStream(const TelemetryStream&) = delete;
    TelemetryStream& operator=(const TelemetryStream&) = delete;

    // --- Writer API (single worker thread only, wait-free, 0 allocations) ---
    void push(const TelemetrySample& sample) noexcept;
    void clear() noexcept;

    // --- Reader API (lock-free, safe from any thread, 0 allocations) ---
    std::span<const TelemetryChannelMeta> channels() const noexcept {
        return {channels_.data(), channel_count_};
    }
    size_t channel_count() const noexcept { return channel_count_; }
    uint64_t write_seq() const noexcept { return write_seq_.load(std::memory_order_acquire); }
    uint64_t epoch() const noexcept { return epoch_.load(std::memory_order_acquire); }

    bool latest(TelemetrySample& out) const noexcept;
    size_t read_window(uint64_t window_us, std::span<TelemetrySample> out,
                       uint64_t* latest_ts_us = nullptr) const noexcept;
    // Per-reader clear: exclude earlier sequences even if a push races with the read.
    size_t read_window_since(uint64_t floor, uint64_t window_us, std::span<TelemetrySample> out,
                             uint64_t* latest_ts_us = nullptr) const noexcept;
    size_t read_latest(size_t max_count, std::span<TelemetrySample> out) const noexcept;

private:
    struct alignas(64) Slot {
        std::atomic<uint64_t> seq{0};          // 0=empty, odd=writing, even=2*(idx+1)
        std::atomic<uint64_t> timestamp_us{0}; // monotonic microseconds
        std::atomic<uint32_t> meta{0};         // [0..15] valid_mask, [16..23] flags, [24..31] mode
        uint32_t reserved{0};
        std::array<std::atomic<float>, kMaxTelemetryChannels> values{};
    };
    static_assert(sizeof(Slot) == 64, "TelemetryStream::Slot must fit one 64B cache line");
    static_assert(std::atomic<uint64_t>::is_always_lock_free);
    static_assert(std::atomic<uint32_t>::is_always_lock_free);
    static_assert(std::atomic<float>::is_always_lock_free);

    static constexpr size_t kMask = kTelemetryRingCapacity - 1;
    static constexpr size_t kMaxReadable = kTelemetryRingCapacity - kTelemetryGuardSlots;

    bool read_slot(uint64_t idx, TelemetrySample& out) const noexcept;

    std::array<TelemetryChannelMeta, kMaxTelemetryChannels> channels_{};
    size_t channel_count_{0};
    alignas(64) std::atomic<uint64_t> write_seq_{0};
    alignas(64) std::atomic<uint64_t> epoch_{0};
    alignas(64) std::atomic<uint64_t> clear_floor_{0};
    std::unique_ptr<Slot[]> slots_;
};

} // namespace canopy
