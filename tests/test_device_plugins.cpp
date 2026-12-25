#include "canopy/session.h"
#include "check.h"
#include <algorithm>
#include <atomic>
#include <cmath>

std::size_t thread_new_calls() noexcept;

using namespace canopy;
namespace {
void compositor() {
    std::vector<CanFrame> sent;
    unsigned calls{};
    TxBusContext bus([&](std::span<const CanFrame> frames) {
        ++calls;
        sent.assign(frames.begin(), frames.end());
        return true;
    });
    std::array<uint8_t, 2> a{3, 4}, b{8, 9};
    CHECK(bus.stage_shared_slot(0x1ff, 0, a));
    CHECK(!bus.stage_shared_slot(0x1ff, 7, b));
    CHECK(bus.stage_shared_slot(0x1ff, 4, b));
    CHECK(bus.flush() && sent.size() == 1 && sent[0].id == 0x1ff && sent[0].dlc == 8);
    std::array<uint8_t, 8> expected{3, 4, 0, 0, 8, 9, 0, 0};
    CHECK(std::equal(expected.begin(), expected.end(), sent[0].data.begin()));
    CHECK(bus.flush() && calls == 1);
    CHECK(bus.stage_shared_slot(0x1ff, 4, b) && bus.flush() && sent.front().data[0] == 0);
    for (unsigned id = 0; id < 16; ++id)
        CHECK(bus.stage_shared_slot(id, 0, a));
    CHECK(!bus.stage_shared_slot(16, 0, a) && bus.flush() && sent.size() == 16);
    for (unsigned id = 0; id <= 16; ++id)
        bus.stage_required_slot(id, 0, a);
    CHECK(!bus.flush() && sent.size() == 16 && bus.flush());
}
void damiao() {
    auto family = make_damiao_family();
    auto one = family->create("one", DamiaoBindConfig{DeviceProfile::dm4310(), 1, 0});
    auto two = family->create("two", DamiaoBindConfig{DeviceProfile::dm4310(), 2, 0});
    DamiaoMitCodec codec;
    auto f1 = codec.encode_feedback(0, {1, 1, 1.5, 2, 0, 51, 44});
    auto f2 = codec.encode_feedback(0, {1, 2, -3, -5, 2, 41, 35});
    std::string summary;
    CHECK(one->on_rx_frame(f1, summary) && !two->on_rx_frame(f1, summary));
    CHECK(two->on_rx_frame(f2, summary) && !one->on_rx_frame(f2, summary));
    CHECK(std::abs(std::static_pointer_cast<const DamiaoState>(one->snapshot())->telemetry->pos - 1.5) <
          0.001);
    CHECK(std::abs(std::static_pointer_cast<const DamiaoState>(two->snapshot())->telemetry->pos + 3) < 0.001);
    std::vector<DiscoveryCandidate> seen;
    family->probe_rx(f1, seen);
    summary.reserve(128);
    TxBusContext bus([](std::span<const CanFrame> frames) { return frames.size() == 1; });
    auto before = thread_new_calls();
    for (int i = 0; i < 1000; ++i) {
        family->probe_rx(f1, seen);
        CHECK(one->on_rx_frame(f1, summary));
        CHECK(bus.stage_shared_slot(0x200, 2, std::span(f1.data).first(2)) && bus.flush());
    }
    CHECK(thread_new_calls() == before);
    for (auto [p, v] : {std::pair{DeviceProfile::dm4340(), 8.}, std::pair{DeviceProfile::dm4340p(), 10.}}) {
        DamiaoMitCodec scaled(p);
        CanFrame f{.dlc = 8, .data = {1, 0xff, 0xff, 0xff, 0xf0, 0}};
        auto t = scaled.decode_feedback(f);
        CHECK(t && t->pos == 12.5 && t->vel == v && t->torque == -28);
    }
}

void virtual_nodes() {
    // Both nodes must receive the command, not just the first responder.
    VirtualCanBus bus(0);
    bus.add_node(make_virtual_damiao_node(20));
    unsigned responses{};
    auto emit = [&](const CanFrame& f) {
        if (f.id >= 0x201 && f.id <= 0x20b)
            return; // Count Damiao nodes only.
        CHECK(f.id >= 0x11 && f.id <= 0x13);
        ++responses;
    };
    bus.transmit(DamiaoMitCodec{}.special(1, MotorAction::Enable), emit);
    CHECK(responses == 2 && bus.transmissions() == 1);
    bus.poll_periodic(0, emit);
    CHECK(responses == 5);
    bus.poll_periodic(0.01, emit);
    CHECK(responses == 5);
    bus.set_telemetry_hz(50);
    bus.poll_periodic(0.02, emit);
    CHECK(responses == 11);
    bus.disarm();
    CHECK(bus.feedback(1).data[0] == 1);
}

void discovery_binding() {
    auto usb = std::make_shared<VirtualUsbTransport>();
    CanopySession session(usb);
    CHECK(session.connect("virtual://wispcan-fd"));
    eventually([&] { return session.snapshot().discoveries.size() == 7; });
    auto c = session.snapshot().discoveries.front();
    auto id = session.bind_discovery(c);
    auto s = session.snapshot();
    CHECK(id && s.devices.size() == 1 && !s.devices[0].enabled && s.devices[0].instance_id == id);
    CHECK(s.discoveries.size() == 7 && s.discovered_devices.size() == 3 && s.discoveries.front().bound);
    CHECK(session.unbind_device(id) && !session.snapshot().discoveries.front().bound);
    CHECK(usb->device()->bus_tx_count() == 0);
}

struct Counters {
    std::atomic_uint ticks{}, snapshots{};
    std::atomic<double> max_gap{};
};
class Controller final : public IDeviceDriver {
    Counters& counts_;
    TxSlotClaim slot_;
    bool active_{};
    void stage(TxBusContext& bus, uint8_t n) {
        std::array<uint8_t, 2> value{n, n};
        CHECK(bus.stage_shared_slot(slot_.can_id, slot_.offset, value));
    }

public:
    Controller(Counters& c, uint8_t offset) : counts_(c), slot_{0x200, offset, 2} {}
    std::string_view family_id() const noexcept override { return "test"; }
    std::string_view name() const noexcept override { return "Controller"; }
    std::string_view model() const noexcept override { return "PID"; }
    std::string binding_summary() const override { return {}; }
    std::span<const TxSlotClaim> claimed_tx_slots() const noexcept override { return {&slot_, 1}; }
    bool enabled() const noexcept override { return active_; }
    bool faulted() const noexcept override { return false; }
    std::string_view disarmed_reason() const noexcept override { return {}; }
    std::string_view fault_text() const noexcept override { return {}; }
    uint32_t desired_tick_us() const noexcept override { return active_ ? 1000 : 0; }
    bool on_rx_frame(const CanFrame&, std::string&) override { return false; }
    void tick(double dt, TxBusContext& bus) override {
        CHECK(dt >= 1e-5 && dt <= 0.05);
        if (active_) {
            counts_.max_gap = std::max(counts_.max_gap.load(), dt);
            stage(bus, slot_.offset + 1);
            ++counts_.ticks;
        }
    }
    bool set_enabled(bool enable, TxBusContext&) override {
        active_ = enable;
        return true;
    }
    void disarm(std::string_view, bool force, TxBusContext& bus) override {
        if (active_ || force)
            stage(bus, 0);
        active_ = false;
    }
    void on_disconnect() override { active_ = false; }
    bool apply_command(const std::any&, TxBusContext&) override { return false; }
    std::shared_ptr<const void> snapshot() const override {
        ++counts_.snapshots;
        return {};
    }
};
class Family final : public IDeviceFamily {
public:
    mutable Counters counts;
    std::string_view family_id() const noexcept override { return "test"; }
    std::string_view display_name() const noexcept override { return "Test controller"; }
    std::unique_ptr<IDeviceDriver> create(std::string, const std::any& offset) const override {
        return std::make_unique<Controller>(counts, std::any_cast<int>(offset));
    }
    void probe_rx(const CanFrame&, std::vector<DiscoveryCandidate>&) const override {}
    bool matches_candidate(const IDeviceDriver&, const DiscoveryCandidate&) const override { return false; }
};
void periodic() {
    auto usb = std::make_shared<VirtualUsbTransport>();
    auto family = std::make_shared<Family>();
    DeviceRegistry registry;
    registry.register_family(family);
    CanopySession session(usb, {}, {}, 2048, {}, std::move(registry));
    auto left = session.bind_device("test", "left", 0);
    CHECK(left && !session.bind_device("test", "overlap", 1));
    auto right = session.bind_device("test", "right", 2);
    CHECK(right && session.connect("virtual://wispcan-fd"));
    CHECK(session.set_device_enabled(left, true) && session.set_device_enabled(right, true));
    auto start = std::chrono::steady_clock::now();
    auto before = family->counts.ticks.load();
    auto snapshots = family->counts.snapshots.load();
    eventually([&] { return family->counts.ticks - before >= 200; }, 200ms);
    auto seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    std::cout << "Two controllers: " << (family->counts.ticks - before) / (2 * seconds)
              << " cycles/s per driver\n";
    CHECK(family->counts.snapshots - snapshots < 30);
    // Hold the first periodic EP0 transfer across several publications. A fast
    // virtual RPC alone would not distinguish polling on the control thread.
    auto demo = usb->device();
    demo->gate().arm("link_diag_reply");
    demo->inject_rx_overruns(7);
    CHECK(demo->gate().wait_until_hit("link_diag_reply", 2s));
    CHECK(session.snapshot().diag.rx_overruns < 7);
    auto sequence = session.snapshot().trace_sequence;
    before = family->counts.ticks.load();
    start = std::chrono::steady_clock::now();
    std::this_thread::sleep_for(170ms);
    seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    auto rate = (family->counts.ticks - before) / (2 * seconds);
    CHECK(session.snapshot().trace_sequence > sequence);
    demo->gate().release("link_diag_reply");
    eventually([&] { return session.snapshot().diag.rx_overruns >= 7; });
    std::cout << "During delayed diagnostics: " << rate << " cycles/s per driver; max gap "
              << family->counts.max_gap.load() * 1000 << " ms\n";
    CHECK(rate > 900 && family->counts.max_gap < 0.025);
    CHECK(session.trigger_estop());
    auto stopped = usb->device()->bus_tx_count();
    eventually([&] {
        auto frames = session.trace();
        bool merged = false;
        for (auto& f : frames)
            if (f.id == 0x200 && f.source == FrameSource::HostTx) {
                if (f.data[0] == 1 && f.data[1] == 1 && f.data[2] == 3 && f.data[3] == 3)
                    merged = true;
                if (merged && std::ranges::all_of(f.data, [](auto b) { return !b; }))
                    return true;
            }
        return false;
    });
    std::this_thread::sleep_for(15ms);
    CHECK(usb->device()->bus_tx_count() == stopped);
}
} // namespace
int main() try {
    compositor();
    damiao();
    virtual_nodes();
    discovery_binding();
    periodic();
}
TEST_END
