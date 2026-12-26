#include "canopy/telemetry.h"
#include <algorithm>
#include <limits>

namespace canopy {
TelemetryStream::TelemetryStream(std::span<const TelemetryChannelMeta> channels)
    : channel_count_(std::min(channels.size(), kMaxTelemetryChannels)),
      slots_(std::make_unique<Slot[]>(kTelemetryRingCapacity)) {
    std::copy_n(channels.begin(), channel_count_, channels_.begin());
}

void TelemetryStream::push(const TelemetrySample& sample) noexcept {
    const uint64_t idx = write_seq_.load(std::memory_order_relaxed);
    Slot& slot = slots_[idx & kMask];

    // 1. Mark slot as in-progress (odd generation)
    slot.seq.store(idx * 2 + 1, std::memory_order_relaxed);
    std::atomic_thread_fence(std::memory_order_release);

    // 2. Store payload with relaxed atomic writes (compiles to plain MOV on x86_64/ARM64;
    //    eliminates C++ data-race UB under ThreadSanitizer)
    slot.timestamp_us.store(sample.timestamp_us, std::memory_order_relaxed);
    const uint32_t packed = static_cast<uint32_t>(sample.valid_mask) |
                            (static_cast<uint32_t>(sample.flags) << 16) |
                            (static_cast<uint32_t>(sample.mode) << 24);
    slot.meta.store(packed, std::memory_order_relaxed);
    for (size_t i = 0; i < channel_count_; ++i)
        slot.values[i].store(sample.values[i], std::memory_order_relaxed);

    // 3. Publish completed slot (even generation) and advance head
    slot.seq.store(idx * 2 + 2, std::memory_order_release);
    write_seq_.store(idx + 1, std::memory_order_release);
}

void TelemetryStream::clear() noexcept {
    // Never reuse slot generations: a reader may be suspended across a clear.
    clear_floor_.store(write_seq_.load(std::memory_order_relaxed), std::memory_order_release);
    epoch_.fetch_add(1, std::memory_order_release);
}

bool TelemetryStream::read_slot(uint64_t idx, TelemetrySample& out) const noexcept {
    const Slot& slot = slots_[idx & kMask];
    const uint64_t expected = idx * 2 + 2;
    const uint64_t s1 = slot.seq.load(std::memory_order_acquire);
    if (s1 != expected)
        return false;

    out.timestamp_us = slot.timestamp_us.load(std::memory_order_relaxed);
    const uint32_t packed = slot.meta.load(std::memory_order_relaxed);
    out.valid_mask = static_cast<uint16_t>(packed & 0xFFFFu);
    out.flags = static_cast<uint8_t>((packed >> 16) & 0xFFu);
    out.mode = static_cast<uint8_t>((packed >> 24) & 0xFFu);
    for (size_t i = 0; i < channel_count_; ++i)
        out.values[i] = slot.values[i].load(std::memory_order_relaxed);

    std::atomic_thread_fence(std::memory_order_acquire);
    const uint64_t s2 = slot.seq.load(std::memory_order_relaxed);
    return s2 == expected;
}

bool TelemetryStream::latest(TelemetrySample& out) const noexcept { return read_latest(1, {&out, 1}) == 1; }

size_t TelemetryStream::read_latest(size_t max_count, std::span<TelemetrySample> out) const noexcept {
    return read_window(std::numeric_limits<uint64_t>::max(), out.first(std::min(max_count, out.size())));
}

size_t TelemetryStream::read_window(uint64_t window_us, std::span<TelemetrySample> out,
                                    uint64_t* latest_ts_us) const noexcept {
    return read_window_since(0, window_us, out, latest_ts_us);
}

size_t TelemetryStream::read_window_since(uint64_t floor, uint64_t window_us,
                                          std::span<TelemetrySample> out,
                                          uint64_t* latest_ts_us) const noexcept {
    const auto generation = epoch();
    floor = std::max(floor, clear_floor_.load(std::memory_order_acquire));
    auto head = write_seq();
    if (head <= floor || out.empty())
        return 0;
    auto first = std::max(floor, head > kMaxReadable ? head - kMaxReadable : 0);
    TelemetrySample probe;
    for (int attempt = 0;; ++attempt, --head) {
        if (head == first || attempt == 4)
            return 0;
        if (read_slot(head - 1, probe))
            break;
    }
    if (latest_ts_us)
        *latest_ts_us = probe.timestamp_us;
    if (probe.timestamp_us > window_us) {
        const auto cutoff = probe.timestamp_us - window_us;
        auto end = head;
        while (first < end) {
            auto mid = first + (end - first) / 2;
            if (!read_slot(mid, probe) || probe.timestamp_us < cutoff)
                first = mid + 1;
            else
                end = mid;
        }
    }
    if (head - first > out.size())
        first = head - out.size();
    size_t count = 0;
    for (auto i = first; i < head; ++i)
        if (read_slot(i, out[count]))
            ++count;
    return epoch() == generation ? count : 0;
}
} // namespace canopy
