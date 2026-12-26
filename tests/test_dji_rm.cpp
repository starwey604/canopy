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
        double limit = voltage ? 25000 : m == C610_M2006 ? 10 : m == C620_M3508 ? 20 : 3;
        CHECK(s.mech.soft_output_limit == limit && s.full_tuning.vel.output_limit == limit);
        CHECK(s.full_tuning.pos.output_limit == dji_spec(m).no_load_rad_s);
        CHECK(std::abs(s.mit_config.torque_limit - dji_spec(m).peak_torque) < 1e-9);
        CHECK(d->set_enabled(true, tx) && d->desired_tick_us() == 1000);
        CHECK(d->apply_command(DjiCommand{DjiTarget{-100000}}, tx));
        d->tick(.001, tx);
        CHECK(tx.flush());
        CHECK(sent.id == slot.can_id && sent.dlc == 8 &&
              word(sent, slot.offset) == (voltage ? -25000 : m == C610_M2006 ? -10000 : -16384));
        auto tuning = s.full_tuning;
        tuning.soft_output_limit = voltage ? 8000 : m == GM6020 ? 1.5 : 4;
        CHECK(d->apply_command(DjiCommand{tuning}, tx));
        d->tick(.001, tx);
        CHECK(tx.flush());
        CHECK(word(sent, slot.offset) ==
              (voltage ? -8000 : m == C610_M2006 ? -4000 : m == C620_M3508 ? -3277 : -8192));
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
void switch_drive() {
    auto family = make_dji_rm_family();
    CanFrame sent;
    TxBusContext tx([&](auto frames) {
        CHECK(frames.size() == 1);
        sent = frames.front();
        return true;
    });
    for (auto model : {C610_M2006, C620_M3508}) {
        auto d = family->create("geared", DjiBindConfig{model, 1});
        CHECK(!d->apply_command(DjiCommand{Voltage}, tx));
        CHECK(!d->apply_command(DjiCommand{Current}, tx));
    }
    auto d = family->create("gimbal", DjiBindConfig{GM6020, 1});
    auto send = [&](DjiCommand cmd) { return d->apply_command(cmd, tx); };
    for (auto drive : {Current, Voltage}) {
        bool volt = drive == Voltage;
        auto old_id = volt ? 0x1ffu : 0x1feu;
        CHECK(d->set_enabled(true, tx));
        CHECK(send(volt ? DjiDirectUnit::Volts : DjiDirectUnit::TorqueNm));
        CHECK(send(DjiTarget{.5}));
        CHECK(send(drive) && !send(DjiDriveMode(2)) && d->enabled());
        d->tick(.001, tx);
        CHECK(tx.flush() && sent.id == old_id && word(sent, 0) != 0);
        CHECK(send(volt ? Current : Voltage));
        CHECK(!d->enabled() && tx.has_shared_frame(old_id));
        CHECK(tx.flush() && sent.id == old_id && !word(sent, 0));
        CHECK(d->claimed_tx_slots().front().can_id == (volt ? 0x1feu : 0x1ffu));
        auto s = state(*d);
        CHECK(s.config.drive != drive && !s.target && s.direct_unit == DjiDirectUnit::Native);
        CHECK(s.mech.soft_output_limit == (volt ? 3. : 25000.));
        CHECK(s.full_tuning.vel.output_limit == s.mech.soft_output_limit);
        CHECK(s.full_tuning.vel.kp == (volt ? .10 : 300));
        CHECK(s.full_tuning.vel.ki == (volt ? .15 : 450));
        CHECK(s.full_tuning.vel.kd == 0);
    }
}
void switch_conflicts() {
    CanopySession session(std::make_shared<VirtualUsbTransport>());
    auto gm = session.bind_device("dji_rm", "gimbal", DjiBindConfig{GM6020, 1});
    auto drive = [&](DjiDriveMode mode) { return session.send_device_command(gm, DjiCommand{mode}); };
    CHECK(gm && drive(Voltage) && drive(Current));
    auto dm = session.bind_motor("conflict", DeviceProfile::damiao_default(), 0x1ff, 0x11);
    CHECK(dm && !drive(Voltage) && !session.send_device_command(dm, DjiCommand{Voltage}));
    CHECK(session.connect("virtual://wispcan-fd") && session.set_device_enabled(gm, true));
    CHECK(!drive(Voltage));
    auto dev = session.snapshot().devices.front();
    CHECK(dev.enabled && dev.claimed_tx_slots.front().can_id == 0x1fe);
    CHECK(session.unbind_device(dm));
    // No virtual ESC at this address: the write stays pending until timeout.
    dm = session.bind_motor("pending", DeviceProfile::damiao_default(), 0x42, 0x11);
    CHECK(dm && session.send_device_command(dm, DamiaoCommand{DamiaoWriteParams{{{8, 0x1ff}}}}));
    CHECK(!drive(Voltage) && session.snapshot().devices.front().enabled);
    CHECK(session.unbind_device(dm));
    CHECK(drive(Voltage));
    dev = session.snapshot().devices.front();
    CHECK(!dev.enabled && dev.claimed_tx_slots.front().can_id == 0x1ff);
}
void no_response() {
    auto d = make_dji_rm_family()->create("silent", DjiBindConfig{GM6020, 1});
    CanFrame f{.id = 0x205, .dlc = 8};
    std::string summary;
    TxBusContext tx([](auto) { return true; });
    auto run = [&](int ms) {
        auto before = thread_new_calls();
        for (int i = 0; i < ms; ++i) {
            CHECK(d->on_rx_frame(f, summary));
            d->tick(.001, tx);
            CHECK(tx.flush());
        }
        CHECK(thread_new_calls() == before);
        return state(*d).current_no_response;
    };
    auto arm = [&] {
        CHECK(d->set_enabled(true, tx) && !state(*d).current_no_response);
        CHECK(d->apply_command(DjiCommand{DjiTarget{-.5}}, tx));
    };
    arm();
    CHECK(!run(499) && run(1));
    CHECK(d->set_enabled(false, tx) && tx.flush() && state(*d).current_no_response);
    arm();
    CHECK(run(500));
    put(f, 4, 550); // ~0.101 A
    CHECK(!run(1));
    put(f, 4, 0);
    CHECK(run(500));
    CHECK(d->apply_command(DjiCommand{Voltage}, tx) && tx.flush() && !state(*d).current_no_response);
    CHECK(d->apply_command(DjiCommand{Current}, tx));
    arm();
    CHECK(run(500));
    d->on_disconnect();
    CHECK(!state(*d).current_no_response);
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
void impedance() {
    auto c610 = dji_spec(C610_M2006), c620 = dji_spec(C620_M3508), gm = dji_spec(GM6020);
    CHECK(c610.gear == 36 && c610.kt == .18 && c610.kt_rotor == .005 && c610.r_phase == .461 &&
          c610.ke_rotor == .00805 && c610.amps == 10 && c610.raw_current == 10000 && c610.rated_torque == 1 &&
          c610.peak_torque == 1.8);
    CHECK(c620.gear == 3591. / 187 && c620.kt == .30 && c620.kt_rotor == .30 / c620.gear &&
          c620.r_phase == .194 && c620.ke_rotor == .02032 && c620.amps == 20 && c620.raw_current == 16384 &&
          c620.rated_torque == 3 && c620.peak_torque == 6);
    CHECK(gm.kt == .741 && gm.gear == 1 && gm.kt_rotor == .741 && gm.r_phase == 1.8 &&
          gm.ke_rotor == .71636 && gm.v_bus_nominal == 24 && gm.amps == 3 && gm.raw_current == 16384 &&
          gm.rated_torque == 1.2 && gm.peak_torque == 2.223);
    for (auto c : {DjiBindConfig{C610_M2006, 1}, DjiBindConfig{C620_M3508, 2}, DjiBindConfig{GM6020, 1},
                   DjiBindConfig{GM6020, 1, Voltage}}) {
        auto d = make_dji_rm_family()->create("impedance", c);
        auto stream = d->telemetry_stream();
        CHECK(stream && stream->channel_count() == 10 && stream->channels()[9].key == "voltage_cmd");
        bool volt = c.drive == Voltage;
        auto spec = dji_spec(c.model);
        CanFrame f{.id = dji_rx_id(c), .dlc = 8, .timestamp_us = 1234}, sent;
        TxBusContext tx([&](auto frames) {
            sent = frames.front();
            return true;
        });
        auto send = [&](DjiCommand cmd) { CHECK(d->apply_command(cmd, tx)); };
        std::string summary;
        summary.reserve(128);
        TelemetrySample sample;
        auto read = [&] {
            CHECK(d->on_rx_frame(f, summary));
            CHECK(stream->latest(sample) && sample.timestamp_us == f.timestamp_us);
            f.timestamp_us += 1000;
        };
        auto step = [&] {
            d->tick(.001, tx);
            CHECK(tx.flush());
            return word(sent, dji_slot(c).offset);
        };
        put(f, 0, 4563);
        put(f, 2, 19);
        put(f, 4, spec.raw_current / 2);
        read();
        auto measured = c.model == C610_M2006 ? 0x55 : 0xd5;
        CHECK(sample.valid_mask == measured && !sample.flags);
        CHECK(d->set_enabled(true, tx));
        CHECK(step() == 0);
        read();
        CHECK(sample.valid_mask == (measured | 0x120 | (volt ? 0x200 : 0)));
        send(DjiControlMode::Position);
        auto s = state(*d);
        CHECK(s.target == s.position);
        auto t = s.full_tuning;
        t.pos.kd = t.vel.kd = 10;
        t.vel.ki = t.vel.kp = 0;
        send(t);
        CHECK(step() == 0);
        send(DjiControlMode::Mit);
        s = state(*d);
        CHECK(s.mit_target.p_ref == s.position && !s.mit_target.v_ref && !s.mit_target.t_ff);
        step();
        CHECK(std::abs(state(*d).command_torque + s.mit_target.kd * s.velocity) < .0005);
        send(DjiSetZero{});
        CHECK(state(*d).position == 0 && state(*d).mit_target.p_ref == 0);
        send(DjiMitTarget{.1, s.velocity + .2, 1, .2, .02});
        auto expected = volt ? std::lround((.16 / .741 * 1.8 + .71636 * 19 * turn / 60) / 24 * 25000)
                             : std::lround(.16 / spec.kt * spec.raw_current / spec.amps);
        CHECK(step() == expected && state(*d).raw_tx_cmd == expected);
        read();
        CHECK(sample.valid_mask == (measured | 0x12a | (volt ? 0x200 : 0)) &&
              sample.flags == kTelemetryEnabled && sample.mode == 3 && sample.values[1] == .1f &&
              std::abs(sample.values[5] - .16) < .0005);
        if (volt) {
            put(f, 2, 133);
            read();
            send(DjiMitTarget{0, 0, 0, 0, .741});
            CHECK(step() == std::lround((1.8 + .71636 * 133 * turn / 60) / 24 * 25000));
            auto m = s.mech;
            m.soft_output_limit = 8000;
            send(m);
            CHECK(step() == 8000);
            send(s.mech);
            auto cfg = s.mit_config;
            cfg.r_phase = 2;
            cfg.ke_rotor = .5;
            cfg.v_bus = 20;
            send(cfg);
            CHECK(step() == std::lround((2 + .5 * 133 * turn / 60) / 20 * 25000));
        } else {
            auto cfg = s.mit_config;
            cfg.torque_limit = .12;
            send(cfg);
            send(DjiMitTarget{0, 0, 0, 0, -20});
            CHECK(step() == std::lround(-.12 / spec.kt * spec.raw_current / spec.amps));
            auto m = s.mech;
            m.current_limit_a = .1;
            send(m);
            CHECK(step() == std::lround(-.1 * spec.raw_current / spec.amps));
        }
        auto cycle = [&] {
            read();
            step();
        };
        cycle();
        auto before = thread_new_calls();
        for (int i = 0; i < 1000; i++)
            cycle();
        CHECK(thread_new_calls() == before && stream->write_seq() >= 1000);
        send(DjiControlMode::Position);
        cycle();
        before = thread_new_calls();
        for (int i = 0; i < 1000; i++)
            cycle();
        CHECK(thread_new_calls() == before);
        auto m = state(*d).mech;
        m.watchdog_ms = 50;
        send(m);
        for (int i = 0; i < 60; ++i) {
            d->tick(.001, tx);
            CHECK(tx.flush());
        }
        CHECK(!d->enabled() && d->disarmed_reason() == "反馈超时已失能" && !state(*d).raw_tx_cmd &&
              !word(sent, dji_slot(c).offset));
        read();
        CHECK(sample.valid_mask == measured);
        d->on_disconnect();
        CHECK(d->telemetry_stream() == stream && stream->latest(sample));
    }
}
void arm_before_feedback() {
    auto d = make_dji_rm_family()->create("waiting", DjiBindConfig{GM6020, 1});
    TxBusContext tx([](auto batch) { return word(batch.front(), 0) == 0; });
    CHECK(d->apply_command(DjiCommand{DjiControlMode::Mit}, tx) && d->set_enabled(true, tx));
    d->tick(.001, tx);
    CHECK(tx.flush());
    CanFrame f{.id = 0x205, .dlc = 8};
    put(f, 0, 4096);
    std::string summary;
    CHECK(d->on_rx_frame(f, summary));
    d->tick(.001, tx);
    CHECK(tx.flush() && state(*d).mit_target.p_ref == turn / 2);
}
void custom_tuning() {
    DjiBindConfig c{C620_M3508, 2, Current, 2000, 1.};
    auto family = make_dji_rm_family();
    auto bare = family->create("bare", c);
    CHECK(state(*bare).mech.kt_effective == .30 / (3591. / 187));
    c.custom_kt = .25;
    auto d = family->create("custom", c);
    TxBusContext tx([](auto) { return true; });
    CanFrame f{.id = 0x202, .dlc = 8};
    std::string summary;
    put(f, 4, 8192);
    put(f, 2, 60);
    CHECK(d->on_rx_frame(f, summary));
    auto s = state(*d);
    CHECK(s.torque == 2.5 && std::abs(s.velocity - turn) < 1e-10 && s.mech.kt_effective == .25);
    auto send = [&](DjiCommand cmd) { return d->apply_command(cmd, tx); };
    auto m = s.mech;
    m.soft_pos_limit_active = true;
    m.pos_limit_min = -1;
    m.pos_limit_max = 1;
    CHECK(send(m) && d->set_enabled(true, tx));
    CHECK(send(DjiControlMode::Position) && send(DjiTarget{5}) && state(*d).target == 1);
    auto t = s.full_tuning;
    t.pos = {2, 1, .1, .01, 1, .2};
    t.vel = {0, 0, .002, 1, 2, .25};
    CHECK(send(t));
    CHECK(state(*d).mech.soft_output_limit == 2 && state(*d).tuning.vel_kd == .002);
    t.vel.d_filter_alpha = 0;
    CHECK(!send(t));
    d->tick(.002, tx);
    CHECK(tx.flush() && state(*d).vel_ref == 1 && state(*d).command == 0);
    put(f, 2, 30);
    CHECK(d->on_rx_frame(f, summary));
    d->tick(.002, tx);
    CHECK(tx.flush() && std::abs(state(*d).command - turn / 8) < 1e-8);
    CHECK(send(DjiResetDefaults{}));
    auto defaults = state(*d).full_tuning;
    CHECK(defaults.vel.output_limit == 20 && defaults.pos.output_limit == 49.1);
    CHECK(send(DjiControlMode::Direct) && tx.flush());
    CHECK(send(DjiDirectUnit::TorqueNm) && send(DjiTarget{.5}));
    d->tick(.002, tx);
    CHECK(tx.flush() && state(*d).command == 2);
    CHECK(send(DjiDirectUnit::Native) && state(*d).target == 2);
}
void virtual_mit() {
    for (auto c : {DjiBindConfig{C610_M2006, 1}, DjiBindConfig{C620_M3508, 2}, DjiBindConfig{GM6020, 1},
                   DjiBindConfig{GM6020, 1, Voltage}}) {
        VirtualCanBus bus(1000);
        if (c.drive == Voltage)
            CHECK(bus.set_dji_gm6020_mode(1, Voltage));
        auto d = make_dji_rm_family()->create("closed loop", c);
        TxBusContext tx([&](auto frames) {
            bus.transmit(frames.front());
            return true;
        });
        std::string summary;
        double now = 0;
        auto receive = [&] {
            bus.poll_periodic(now, [&](const CanFrame& f) { d->on_rx_frame(f, summary); });
        };
        receive();
        CHECK(state(*d).measured && d->set_enabled(true, tx));
        CHECK(d->apply_command(DjiCommand{DjiControlMode::Mit}, tx));
        auto run = [&](DjiMitTarget t, double expected) {
            CHECK(d->apply_command(DjiCommand{t}, tx));
            for (int i = 0; i < 3000; ++i) {
                d->tick(.001, tx);
                CHECK(tx.flush());
                bus.advance(.001);
                now += .001;
                receive();
            }
            auto s = state(*d);
            CHECK(d->enabled() && std::abs(s.position - expected) < .05 && std::abs(s.velocity) < .2 &&
                  std::abs(s.torque) < .05);
        };
        auto t = state(*d).mit_target;
        t.p_ref = 2;
        run(t, 2);
        run({0, 0, 2, .2, .3}, .15);
    }
}
void sharing() {
    auto usb = std::make_shared<VirtualUsbTransport>();
    CanopySession session(usb);
    auto bind = [&](DjiBindConfig c) { return session.bind_device("dji_rm", "bench", c); };
    CHECK(!bind({GM6020, 8}) && !bind({C610_M2006, 0}) && !bind({C620_M3508, 9}));
    CHECK(!bind({C610_M2006, 1, Current, 499}) && !bind({C610_M2006, 1, Current, 10001}));
    auto a = bind({C620_M3508, 5});
    CHECK(a && !bind({GM6020, 1, Voltage}));
    CHECK(!bind({GM6020, 1, Current}));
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
    // Switching b must flush zero on 0x1FF without zeroing a's slot.
    run(a, 4);
    eventually([&] { return merged(3277); });
    cursor = session.snapshot().trace_sequence;
    CHECK(session.send_device_command(b, DjiCommand{Current}));
    eventually([&] {
        for (auto& f : session.trace_since(cursor, session.snapshot()))
            if (f.source == FrameSource::HostTx && f.id == 0x1ff && !word(f, 2)) {
                CHECK(word(f, 0) == 3277);
                return true;
            }
        return false;
    });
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
    // Exercise the session clock, USB feedback and shared 0x200 compositor together.
    auto hold = [&](int j) {
        CHECK(session.send_device_command(ids[j], DjiCommand{DjiSetZero{}}));
        control(j, DjiControlMode::Mit, 2);
    };
    auto settled = [&](int j) {
        auto s = sample(j);
        return std::abs(s.position - 2) < .05 && std::abs(s.velocity) < .2 && std::abs(s.torque) < .05;
    };
    for (int j = 0; j < 3; ++j)
        hold(j);
    eventually([&] { return settled(0) && settled(1) && settled(2); }, 4s);
    CHECK(session.unbind_device(ids[2]) && device->set_dji_gm6020_mode(1, Voltage));
    ids[2] = session.bind_device("dji_rm", "voltage", DjiBindConfig{GM6020, 1, Voltage});
    CHECK(ids[2]);
    eventually([&] { return sample(2).measured; });
    CHECK(session.set_device_enabled(ids[2], true));
    hold(2);
    eventually([&] { return settled(2); }, 4s);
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
    CHECK(device->inject_dji_fault(0x201, 0));
    eventually([&] { return session.set_device_enabled(ids[0], true); });
}
} // namespace
int main() try {
    protocol();
    switch_drive();
    switch_conflicts();
    no_response();
    encoder_and_pid();
    impedance();
    arm_before_feedback();
    custom_tuning();
    virtual_mit();
    sharing();
    voltage();
    live();
}
TEST_END
