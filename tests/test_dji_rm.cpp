#include "canopy/devices/dji_rm.h"
#include "canopy/session.h"
#include "check.h"
#include <algorithm>
#include <cmath>
#include <numbers>

std::size_t thread_new_calls() noexcept;
using namespace canopy;
namespace {
using enum DjiModel;
using enum DjiDriveMode;
constexpr double turn = 2 * std::numbers::pi;
int word(const CanFrame& f, int i) {
    return int16_t(f.data[i] * 256 + f.data[i + 1]);
}
void put(CanFrame& f, int i, int n) {
    f.data[i] = uint16_t(n) >> 8;
    f.data[i + 1] = uint8_t(n);
}
auto state(IDeviceDriver& d) {
    return *std::static_pointer_cast<const DjiState>(d.snapshot());
}
void protocol() {
    auto family = make_dji_rm_family();
    CanFrame sent;
    TxBusContext tx([&](auto frames) {
        CHECK(frames.size() == 1);
        sent = frames[0];
        return true;
    });
    for (auto config : {DjiBindConfig{C610_M2006, 1}, DjiBindConfig{C620_M3508, 5},
                        DjiBindConfig{GM6020, 7, Current}, DjiBindConfig{GM6020, 6, Voltage}}) {
        auto d = family->create("test", config);
        auto slot = d->claimed_tx_slots()[0];
        auto m = config.model;
        bool voltage = config.drive == Voltage;
        CHECK(slot.can_id == (m == GM6020 ? (voltage ? 0x2ff : 0x2fe) : m == C610_M2006 ? 0x200 : 0x1ff));
        CHECK(slot.offset == (config.id - 1) % 4 * 2 && slot.length == 2);
        CanFrame f{.id = uint32_t((m == GM6020 ? 0x204 : 0x200) + config.id), .dlc = 8};
        put(f, 0, 4080);
        put(f, 2, -120);
        put(f, 4, m == C610_M2006 ? -5000 : -8192);
        f.data[6] = 41;
        std::string summary;
        CHECK(d->on_rx_frame(f, summary));
        auto s = state(*d);
        CHECK(s.current == (m == C610_M2006 ? -5 : m == C620_M3508 ? -10 : -1.5));
        CHECK(s.temperature == (m == C610_M2006 ? 0 : 41));
        CHECK(std::abs(s.velocity + 2 * turn / dji_spec(m).gear) < 1e-8);
        CHECK(d->set_enabled(true, tx) && d->desired_tick_us() == 1000);
        CHECK(d->apply_command(DjiCommand{DjiTarget{-100000}}, tx));
        d->tick(.001, tx);
        CHECK(tx.flush());
        CHECK(sent.id == slot.can_id && sent.dlc == 8 &&
              word(sent, slot.offset) == (voltage           ? -8000
                                          : m == C610_M2006 ? -3000
                                          : m == C620_M3508 ? -3277
                                                            : -8192));
        CHECK(!family->decode_frame_detail(sent).empty() && !family->decode_frame_detail(f).empty());
        f.extended = true;
        CHECK(!d->on_rx_frame(f, summary));
        CHECK(d->set_enabled(false, tx) && tx.flush() && !word(sent, slot.offset) && !d->desired_tick_us());
    }
    CHECK(dji_error(C610_M2006, 6) == "电机堵转" && dji_error(C620_M3508, 8) == "电机过热(≥125°C)");
    for (uint32_t id = 0x201; id <= 0x20b; ++id) {
        CanFrame f{.id = id, .dlc = 8};
        f.data[6] = 26;
        std::vector<DiscoveryCandidate> out;
        family->probe_rx(f, out);
        family->probe_rx(f, out);
        bool overlap = id >= 0x205 && id <= 0x208;
        CHECK(out.size() == (overlap ? 2u : 1u));
        auto d = family->create("a", out.front().bind_config);
        for (auto& c : out)
            CHECK(c.ambiguous == overlap && family->matches_candidate(*d, c));
    }
}
void encoder_and_pid() {
    auto family = make_dji_rm_family();
    auto d = family->create("test", DjiBindConfig{GM6020, 1});
    std::string summary;
    summary.reserve(128);
    CanFrame f{.id = 0x205, .dlc = 8}, sent;
    TxBusContext tx([&](auto batch) {
        sent = batch.front();
        return true;
    });
    auto measure = [&](int n) {
        put(f, 0, n);
        CHECK(d->on_rx_frame(f, summary));
        return state(*d).position;
    };
    measure(8190);
    CHECK(std::abs(measure(3) - (8195 * turn / 8192)) < 1e-9);
    CHECK(d->apply_command(DjiCommand{DjiSetZero{}}, tx));
    CHECK(std::abs(measure(8189) + 6 * turn / 8192) < 1e-9);
    put(f, 2, 240);
    measure(1500);
    CHECK(d->set_enabled(true, tx));
    CHECK(d->apply_command(DjiCommand{DjiControlMode::Velocity}, tx));
    CHECK(d->apply_command(DjiCommand{DjiTuning{6, .1, 0, 20, 1.5}}, tx));
    CHECK(d->apply_command(DjiCommand{DjiTarget{state(*d).velocity}}, tx));
    d->tick(.001, tx);
    CHECK(tx.flush() && word(sent, 0) == 0); // nonzero measurement, large Kd
    put(f, 2, 230);
    measure(1600);
    d->tick(.001, tx);
    CHECK(tx.flush() && word(sent, 0) == 8192);
    CHECK(d->apply_command(DjiCommand{DjiControlMode::Position}, tx));
    auto cycle = [&] {
        CHECK(d->on_rx_frame(f, summary));
        d->tick(.001, tx);
        CHECK(tx.flush());
        CHECK(family->decode_frame_summary(f, summary));
    };
    cycle();
    auto before = thread_new_calls();
    for (int i = 0; i < 1000; ++i)
        cycle();
    CHECK(thread_new_calls() == before);
}
void sharing() {
    auto usb = std::make_shared<VirtualUsbTransport>();
    CanopySession session(usb);
    auto bind = [&](DjiBindConfig c) { return session.bind_device("dji_rm", "bench", c); };
    CHECK(!bind({GM6020, 8}) && !bind({C610_M2006, 0}) && !bind({C620_M3508, 9}));
    CHECK(!bind({C610_M2006, 1, Current, 499}) && !bind({C610_M2006, 1, Current, 10001}));
    auto a = bind({C620_M3508, 5});
    CHECK(a && !bind({GM6020, 1, Voltage}));
    auto b = bind({GM6020, 2, Voltage});
    CHECK(b && session.connect("virtual://wispcan-fd"));
    auto run = [&](uint64_t id, double value) {
        CHECK(session.set_device_enabled(id, true) &&
              session.send_device_command(id, DjiCommand{DjiTarget{value}}));
    };
    run(a, 2);
    run(b, -3000);
    auto merged = [&](int first) {
        for (auto& f : session.trace())
            if (f.source == FrameSource::HostTx && f.id == 0x1ff && word(f, 0) == first &&
                word(f, 2) == -3000)
                return true;
        return false;
    };
    eventually([&] { return merged(1638); });
    auto cursor = session.snapshot().trace_sequence;
    CHECK(session.set_device_enabled(a, false));
    eventually([&] { return merged(0); });
    for (auto& f : session.trace_since(cursor, session.snapshot()))
        if (f.source == FrameSource::HostTx && f.id == 0x1ff && !word(f, 0))
            CHECK(word(f, 2) == -3000);
}
void voltage() {
    VirtualCanBus bus(1000);
    CanFrame cmd{.id = 0x1ff, .dlc = 8}, feedback;
    put(cmd, 0, 25000);
    bus.transmit(cmd);
    CHECK(bus.dji_voltage_warnings() == 1);
    CHECK(bus.set_dji_gm6020_mode(1, Voltage));
    double now = 0;
    auto step = [&] {
        bus.advance(.001);
        now += .001;
        bus.poll_periodic(now, [&](const CanFrame& f) {
            if (f.id == 0x205)
                feedback = f;
        });
    };
    for (int i = 0; i < 2000; ++i) {
        if (i % 10 == 0)
            bus.transmit(cmd);
        step();
    }
    CHECK(word(feedback, 2) >= 300 && word(feedback, 2) <= 325);
    // Constant current makes the watchdog edge observable independent of back EMF.
    CHECK(bus.set_dji_gm6020_mode(1, Current));
    cmd.id = 0x1fe;
    put(cmd, 0, 8192);
    bus.transmit(cmd);
    for (int i = 0; i < 148; ++i)
        step();
    CHECK(word(feedback, 4) > 8100);
    for (int i = 0; i < 35; ++i)
        step();
    CHECK(std::abs(word(feedback, 4)) < 5);
}
void live() {
    auto usb = std::make_shared<VirtualUsbTransport>();
    auto device = usb->device();
    device->set_telemetry_hz(1000);
    CanopySession session(usb);
    CHECK(session.connect("virtual://wispcan-fd"));
    std::array<uint64_t, 3> ids{};
    unsigned i = 0;
    for (auto c : {DjiBindConfig{C610_M2006, 1}, DjiBindConfig{C620_M3508, 2}, DjiBindConfig{GM6020, 1}}) {
        auto id = session.bind_device("dji_rm", "motor", c);
        CHECK(id);
        ids[i++] = id;
        CHECK(session.set_device_enabled(id, true));
    }
    auto control = [&](int i, DjiControlMode m, double v) {
        CHECK(session.send_device_command(ids[i], DjiCommand{m}) &&
              session.send_device_command(ids[i], DjiCommand{DjiTarget{v}}));
    };
    auto sample = [&](int i) {
        auto snap = session.snapshot();
        auto it = std::ranges::find(snap.devices, ids[i], &DeviceInstanceSnapshot::instance_id);
        CHECK(it != snap.devices.end());
        return *std::static_pointer_cast<const DjiState>(it->state);
    };
    control(0, DjiControlMode::Velocity, 5);
    control(1, DjiControlMode::Velocity, -5);
    eventually(
        [&] { return std::abs(sample(0).velocity - 5) < .12 && std::abs(sample(1).velocity + 5) < .12; });
    std::this_thread::sleep_for(250ms);
    CHECK(std::abs(sample(0).velocity - 5) < .2 && std::abs(sample(1).velocity + 5) < .2);
    for (int j = 0; j < 3; ++j) {
        CHECK(session.send_device_command(ids[j], DjiCommand{DjiSetZero{}}));
        control(j, DjiControlMode::Position, 14);
    }
    auto start = std::chrono::steady_clock::now();
    auto count = device->bus_tx_count();
    std::this_thread::sleep_for(1500ms);
    double rate = (device->bus_tx_count() - count) /
                  (2 * std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count());
    std::cout << "Three cascade controllers: " << rate << " Hz per motor\n";
    CHECK(rate >= 900);
    CHECK(!session.snapshot().host_rx_drops && !session.snapshot().diag.rx_overruns);
    eventually(
        [&] {
            for (int j = 0; j < 3; ++j) {
                auto s = sample(j);
                if (std::abs(s.position - 14) > .09 || std::abs(s.velocity) > .4)
                    return false;
            }
            return true;
        },
        4s);
    control(0, DjiControlMode::Direct, 2);
    control(1, DjiControlMode::Direct, -2);
    auto frame = [&](int a, int b) {
        for (auto& f : session.trace())
            if (f.source == FrameSource::HostTx && f.id == 0x200 && word(f, 0) == a && word(f, 2) == b)
                return true;
        return false;
    };
    eventually([&] { return frame(2000, -1638); });
    CHECK(device->inject_dji_fault(0x201, 6));
    eventually([&] { return frame(0, -1638); });
    CHECK(device->inject_dji_fault(0x202, 8));
    eventually([&] {
        auto snap = session.snapshot();
        for (auto& dev : snap.devices) {
            if (dev.instance_id == ids[0] && (dev.enabled || dev.fault_text != "电机堵转"))
                return false;
            if (dev.instance_id == ids[1] && (dev.enabled || dev.fault_text != "电机过热(≥125°C)"))
                return false;
        }
        return frame(0, 0);
    });
    CHECK(!session.set_device_enabled(ids[0], true));
}
} // namespace
int main() try {
    protocol();
    encoder_and_pid();
    sharing();
    voltage();
    live();
}
TEST_END
