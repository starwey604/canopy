#include "waveform_decimator.h"
#include "check.h"

using namespace canopy;
std::size_t thread_new_calls() noexcept;

namespace {
constexpr std::array<TelemetryChannelMeta, kMaxTelemetryChannels> channels{};
TelemetrySample sample(uint64_t seq) {
    TelemetrySample s{};
    s.timestamp_us = seq * 1000;
    s.mode = uint8_t(seq);
    s.flags = seq & 3;
    for (size_t i = 0; i < channels.size(); ++i)
        s.set(i, float(seq % 10000 + i));
    return s;
}
void history() {
    TelemetryStream stream(channels);
    std::vector<TelemetrySample> out(kTelemetryRingCapacity);
    const auto before = thread_new_calls();
    for (unsigned i = 0; i < 50000; ++i) {
        stream.push(sample(i));
        if (i % 1000 == 999)
            CHECK(stream.read_window(5000000, out) == std::min(i + 1, 5001u));
    }
    CHECK(thread_new_calls() == before);
    CHECK(stream.read_latest(out.size(), out) == kTelemetryRingCapacity - kTelemetryGuardSlots);
    CHECK(stream.read_latest(2, out) == 2 && out[0].timestamp_us == 49998000);
    stream.clear();
    for (unsigned i = 0; i < 40000; ++i) {
        auto s = sample(i);
        if (i % 2)
            s.set(1, NAN);
        stream.push(s);
    }
    uint64_t last{};
    CHECK(stream.read_window(5000000, out, &last) == 5001 && last == 39999000);
    for (size_t i = 0; i < 5001; ++i) {
        auto seq = 34999 + i;
        CHECK(out[i].timestamp_us == seq * 1000);
        CHECK(out[i].has(1) == (seq % 2 == 0));
        if (out[i].has(1))
            CHECK(out[i].values[1] == sample(seq).values[1]);
    }
    CHECK(stream.read_window(5000000, std::span(out).first(3)) == 3 && out[0].timestamp_us == last - 2000);
    CHECK(stream.read_window(0, out) == 1);
    auto head = stream.write_seq();
    stream.clear();
    CHECK(stream.epoch() == 2 && stream.write_seq() == head);
    CHECK(!stream.latest(out[0]) && !stream.read_window(5000000, out));
    for (int i = 0; i < 10; ++i)
        stream.push(sample(i));
    CHECK(stream.read_window(5000000, out) == 10 && !out[0].timestamp_us);
    CHECK(stream.read_window_since(head + 8, 5000000, out) == 2 && out[0].timestamp_us == 8000);
    CHECK(stream.latest(out[0]) && out[0].timestamp_us == 9000);
}

void concurrent() {
    TelemetryStream stream(channels);
    std::vector<TelemetrySample> out(1001);
    std::atomic<bool> done{}, started{};
    std::thread writer([&] {
        stream.push(sample(0));
        started.wait(false);
        for (size_t i = 1; i < 200000; ++i)
            stream.push(sample(i));
        done = true;
    });
    while (!stream.write_seq())
        std::this_thread::yield();
    started = true;
    started.notify_one();
    do {
        auto n = stream.read_window(1000000, out);
        for (size_t i = 0; i < n; ++i) {
            auto& s = out[i];
            CHECK(!i || s.timestamp_us > out[i - 1].timestamp_us);
            auto expected = sample(s.timestamp_us / 1000);
            CHECK(s.mode == expected.mode && s.flags == expected.flags);
            CHECK(s.valid_mask == expected.valid_mask && s.values == expected.values);
        }
    } while (!done);
    writer.join();
    CHECK(stream.latest(out[0]) && out[0].timestamp_us == 199999000);
}

void decimation() {
    std::vector<TelemetrySample> samples(30000);
    for (size_t i = 0; i < samples.size(); ++i) {
        samples[i].timestamp_us = i * 1000;
        samples[i].set(0, i == 12345 ? 9.5f : i >= 20000 && i <= 20100 ? NAN : 0.f);
    }
    std::vector<ui::PlotVertex> out;
    out.reserve(8192);
    auto before = thread_new_calls();
    ui::decimate_channel(samples, 0, {0, 30000000, 0, 600, 0, 10, 0, 10}, out);
    CHECK(thread_new_calls() == before);
    CHECK(out.size() <= 1250);
    bool peak = false;
    unsigned breaks = 0;
    for (size_t i = 0; i < out.size(); ++i) {
        CHECK(!i || out[i].x_px >= out[i - 1].x_px);
        peak |= out[i].y_px == .5f;
        if (std::isnan(out[i].y_px)) {
            ++breaks;
            CHECK(i && i + 1 < out.size() && out[i + 1].dist_px == 0);
            CHECK(out[i - 1].x_px < 400 && out[i + 1].x_px > 402);
        }
    }
    CHECK(peak && breaks == 1);
}
} // namespace
int main() try {
    history();
    concurrent();
    decimation();
    return 0;
}
TEST_END
