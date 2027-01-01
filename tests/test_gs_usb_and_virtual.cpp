#include "check.h"
#include "canopy/gs_usb.h"
#include "canopy/session.h"
#include "canopy/wisp_ext_client.h"
#include <future>
#include <algorithm>
#include <atomic>
using namespace canopy;
// Exercise the same scheduler and cancellation path on hosts without vcan.
struct TestSocket final : ISocketCanBackend {
    std::mutex mutex;
    std::condition_variable changed;
    bool closed = true;
    std::atomic_uint sends{};
    std::vector<AdapterDescriptor> enumerate() override {
        return {{"socketcan://vcan-test", "vcan-test", BackendKind::SocketCan, 0, 0, "", false, true}};
    }
    bool open(const std::string&, CanBitrateConfig) override {
        std::lock_guard lock(mutex);
        closed = false;
        return true;
    }
    void close() override {
        std::lock_guard lock(mutex);
        closed = true;
        changed.notify_all();
    }
    int send(const CanFrame&) override {
        ++sends;
        return 16;
    }
    int receive(CanFrame&, uint32_t) override {
        std::unique_lock lock(mutex);
        changed.wait(lock, [&] { return closed; });
        return Cancelled;
    }
};
int main() try {
    {
        CanopySession defaults;
        const auto adapters = defaults.enumerate_adapters();
        auto has = [&](BackendKind kind) {
            return std::ranges::contains(adapters, kind, &AdapterDescriptor::kind);
        };
        constexpr bool enabled = CANOPY_ENABLE_VIRTUAL_ADAPTERS;
        CHECK(has(BackendKind::VirtualWispCanFd) == enabled);
        CHECK(has(BackendKind::VirtualGenericGsUsb) == enabled);
        CHECK((defaults.virtual_device("virtual://wispcan-fd") != nullptr) == enabled);
    }
    auto transport = std::make_shared<VirtualUsbTransport>();
    auto d = transport->device();
    d->set_telemetry_hz(0);
    auto h = d->open();
    GsUsbClient g(h);
    auto l = g.limits();
    CHECK(l.base.fclk_can == 48000000 && g.config().icount == 0);
    for (auto rate : {125000u, 250000u, 500000u, 1000000u})
        CHECK(gs::calculate_bittiming(48000000, l.base.nominal, rate)->actual_bitrate == rate);
    for (auto rate : {1000000u, 2000000u, 4000000u, 5000000u})
        CHECK(gs::calculate_bittiming(80000000, l.data, rate, true)->actual_bitrate == rate);
    CHECK(!gs::calculate_bittiming(48000000, l.data, 0));
    for (double sp : {0.75, 0.80, 0.875}) {
        auto timing = gs::calculate_bittiming(40000000, l.base.nominal, 1000000, false, sp);
        CHECK(timing && timing->actual_bitrate == 1000000 && timing->actual_sample_point == sp);
    }
    auto data = gs::calculate_bittiming(40000000, l.data, 5000000, true);
    CHECK(data && data->actual_bitrate == 5000000 && data->actual_sample_point == 0.75);
    for (double sp : {0.4, 0.5, 1.0})
        CHECK(!gs::calculate_bittiming(40000000, l.base.nominal, 1000000, false, sp));
    for (unsigned i = 0; i <= 15; ++i)
        CHECK(can_len_to_dlc(can_dlc_to_len(i)) == i);
    CanFrame f{.id = 0x123, .dlc = 8, .data = {1, 2, 3, 4, 5, 6, 7, 8}};
    auto wire = gs::serialize({f, 0x11223344, true});
    CHECK(wire.size() == 24 && wire[0] == 0x44 && wire[3] == 0x11 && wire[4] == 0x23 && wire[5] == 1 &&
          wire[8] == 8 && wire[19] == 8);
    g.start();
    CHECK(g.actual_nominal_sample_point() == 0.75);
    g.identify(true);
    g.identify(false);
    auto time = g.timestamp();
    std::this_thread::sleep_for(5ms);
    auto delta = g.timestamp() - time;
    CHECK(delta >= 4000 && delta < 100000);
    CHECK(g.send(f) == 20);
    CanFrame rx;
    CHECK(g.receive(rx) > 0 && rx.source == FrameSource::HostTx && rx.data == f.data &&
          rx.timestamp_us >= time);
    CHECK(g.receive(rx, 5) == Timeout);
    g.start({.nominal_bitrate = 1000000, .data_bitrate = 5000000, .fd = true, .loopback = true});
    CHECK(g.actual_nominal_bitrate() == 1000000 && g.actual_nominal_sample_point() == 0.875);
    // The 48 MHz virtual device rounds the data phase to 10 quanta (7 before the sample).
    CHECK(g.actual_data_sample_point() == 0.7);
    CHECK(g.actual_data_bitrate() == 4800000);
    f.id = 0x1234567;
    f.extended = f.fd = f.brs = true;
    f.dlc = 64;
    f.data[63] = 0xab;
    wire = gs::serialize({f, gs::rx_echo, true});
    CHECK(wire.size() == 80 && wire[7] == 0x81 && wire[8] == 15 && wire[10] == 6 && wire[75] == 0xab);
    CHECK(g.send(f) == 76);
    for (auto src : {FrameSource::HostTx, FrameSource::Rx}) {
        CHECK(g.receive(rx) == 80);
        CHECK(rx.source == src && rx.extended && rx.fd && rx.brs && rx.dlc == 64 && rx.data == f.data &&
              rx.id == f.id);
    }
    d->inject_error_counters(140, 100);
    CHECK(g.receive(rx) > 0 && rx.source == FrameSource::Error && rx.error && rx.data[6] == 140 &&
          rx.data[7] == 100);
    CHECK(g.state().state == 2 && g.state().rxerr == 100 && g.state().txerr == 140);
    d->inject_bus_off(true);
    CHECK(g.receive(rx) > 0 && rx.error && g.state().state == 3 && g.send(f) < 0);
    d->inject_bus_off(false);
    g.start({.listen_only = true});
    auto count = d->bus_tx_count();
    f = CanFrame{.id = 0x123};
    CHECK(g.send(f) < 0);
    wire = gs::serialize({f, 123});
    CHECK(h->bulk_out(2, wire.data(), wire.size(), 50) < 0);
    CHECK(g.receive(rx, 5) == Timeout && d->bus_tx_count() == count);
    auto blocked = std::async(std::launch::async, [&] { return g.receive(rx, 1000); });
    while (blocked.wait_for(2ms) != std::future_status::ready)
        g.cancel_io();
    CHECK(blocked.get() == Cancelled);
    g.stop();
    h->close();
    const std::string id = "virtual://generic-gsusb";
    auto generic = transport->device(id);
    generic->set_telemetry_hz(0);
    auto gh = generic->open();
    CHECK(gh->control_transfer(0xc1, 0x50, 0, 1, wire.data(), 12, 20) == Stall);
    try {
        WispExtClient w(gh);
        CHECK(false);
    } catch (const WispError&) {
    }
    gh->close();
    CanopySession session(transport, {}, {}, 8);
    CHECK(session.connect(id, {.fd = true, .nominal_sample_point = 0.75, .data_sample_point = 0.80}));
    auto cfg = session.snapshot().config;
    CHECK(cfg.nominal_sample_point == 0.75 && cfg.data_sample_point == 0.80 && cfg.data_bitrate == 4800000);
    CHECK(!session.snapshot().has_wisp_ext && !session.snapshot().mcu_scheduler);
    CHECK(session.configure_slot(7, {f, 1000}));
    CHECK(session.control_slots(WISP_SCHED_START, 128));
    eventually([&] { return session.snapshot().slots[7].tx_ok > 15; });
    CHECK(session.trigger_estop());
    CHECK(!session.snapshot().slots[7].active);
    count = generic->bus_tx_count();
    std::this_thread::sleep_for(25ms);
    CHECK(generic->bus_tx_count() == count);
    eventually([&] {
        auto snap = session.snapshot();
        return snap.trace_sequence >= count && snap.trace_size == 8;
    });
    CHECK(session.trace().size() == 8);
    for (auto& frame : session.trace())
        CHECK(frame.source == FrameSource::HostTx);
    auto captured = session.snapshot();
    CHECK(captured.trace_sequence > captured.trace_size);
    CHECK(session.trace_since(0, captured).size() == 8);
    CHECK(session.trace_since(captured.trace_sequence - 2, captured).size() == 2);
    CHECK(session.trace_since(captured.trace_sequence, captured).empty());
    session.clear_frames();
    CHECK(session.snapshot().capture_epoch != captured.capture_epoch);
    CHECK(session.trace_since(0, captured).empty());
    CHECK(session.snapshot().rows.empty() && session.trace().empty());
    session.disconnect();
    CHECK(session.connect(id));
    std::this_thread::sleep_for(20ms);
    CHECK(generic->bus_tx_count() == count);
    auto socket = std::make_shared<TestSocket>();
    CanopySession other(transport, {}, socket);
    CHECK(other.connect("socketcan://vcan-test"));
    CHECK(other.configure_slot(0, {f, 500}) && other.control_slots(WISP_SCHED_START, 255));
    eventually([&] { return socket->sends >= 5; });
    CHECK(other.trigger_estop());
    auto sent = socket->sends.load();
    other.request_shutdown();
    CHECK(other.snapshot().shutdown_complete && socket->sends == sent);
}
TEST_END
