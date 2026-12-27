#include "canopy/devices/lingkong.h"
#include "canopy/session.h"
#include "check.h"
#include <algorithm>
#include <bit>
#include <numbers>

std::size_t thread_new_calls() noexcept;
using namespace canopy;
namespace {
using enum LingKongProtocol;
using enum LingKongSeries;
using Mode = LingKongControlMode;
using M = LingKongMaintenance;
constexpr double pi = std::numbers::pi;
using Bytes = std::array<uint8_t, 8>;
void check(const CanFrame& f, Bytes b) {
    CHECK(f.dlc == 8 && !f.fd && !f.brs && !f.rtr && std::equal(b.begin(), b.end(), f.data.begin()));
}
CanFrame frame(Bytes b) {
    CanFrame f{.id = 0x141, .dlc = 8};
    std::ranges::copy(b, f.data.begin());
    return f;
}
void golden() {
    using namespace lk;
    check(request(0x9c), {0x9c});
    auto t = state2(frame({0x9c, 0x23, 0xf4, 1, 0x64, 0, 0, 0x80}));
    CHECK(t.temperature == 35 && t.output == 500 && t.speed_dps == 100 && t.encoder == 32768);
    check(request(0x92), {0x92});
    CHECK(multi_angle(frame({0x92, 0x10, 0x27})) == 10000);
    CHECK(multi_angle(frame({0x92, 0xf0, 0xd8, 255, 255, 255, 255, 255})) == -10000);
    CHECK(multi_angle(frame({0x92, 0, 0, 0, 0, 0, 0, 0x80})) == -(1LL << 55));
    check(motion(0xa1, 500), {0xa1, 0, 0, 0, 0xf4, 1});
    check(motion(0xa2, 10000), {0xa2, 0, 0, 0, 0x10, 0x27});
    check(motion(0xa3, 9000), {0xa3, 0, 0, 0, 0x28, 0x23});
    check(param(V240, {6}, false), {0x40, 1, 6});
    CHECK(decode_param(frame({0x40, 1, 6, 0, 4}), V240).value() == 4);
    check(param(V240, {0x1e, 1}, true), {0x42, 1, 0x1e, 0, 1});
    CHECK(decode_param(frame({0x42, 1, 0x1e, 0, 1}), V240).raw == 1);
    check(request(0x44), {0x44, 0, 0, 0, 'S', 'A', 'V', 'E'});
    CHECK(decode_param(frame({0x44, 0, 0, 0, 'S', 'A', 'V', 'E'}), V240).status == Status::Ok);
    CHECK(decode_param(frame({0x42, 0x50, 0x37}), V240).status == Status::OutOfRange);
    auto speed = broadcast(0x281, {10, -10, 0, 100});
    CHECK(speed.id == 0x281);
    check(speed, {10, 0, 0xf6, 255, 0, 0, 100});
    auto mixed = broadcast(0x288, {0x9a, 0x9c, 0x9d, 0x92});
    CHECK(mixed.id == 0x288);
    check(mixed, {0x9a, 0, 0x9c, 0, 0x9d, 0, 0x92});
    check(request(0x18), {0x18, 'A', 'L', 'I', 'G', 'N', '_', '_'});
    check(request(0x19), {0x19});
    check(request(0x1b), {0x1b, 'L', 'I', 'N', 'E', 'A', 'R', '_'});
    check(request(0x20), {0x20, 'R', 'E', 'A', 'L', 'I', 'G', 'N'});
    check(request(7), {7, 'R', 'E', 'B', 'O', 'O', 'T', '_'});
    check(request(0x48), {0x48, 'R', 'E', 'S', 'E', 'T', '_', 'S'});
    check(request(0x4a), {0x4a, 'R', 'E', 'S', 'E', 'T', '_', 'E'});
    check(request(7, V236), {7});
    check(request(0x18, V236), {0x18});
    for (auto op : {0x80, 0x81, 0x88, 0x90, 0x92, 0x93, 0x94, 0x95, 0x9a, 0x9b, 0x9c, 0x9d})
        check(request(op, V236), {uint8_t(op)});
    check(request(0x90, V240, 1), {0x90, 1});
    check(request(0x8c, V240, 0x10), {0x8c, 0x10});
    auto a = state1(frame({0x9a, 0xfb, 0x60, 9, 0x9c, 255, 0x1a, 0xbc}), V240);
    CHECK(a.temperature == -5 && a.voltage == 24 && a.current == -1 && a.state == MotorState::Error &&
          a.errors == 0xabc);
    auto b = state1(frame({0x9b, 26, 0x60, 9, 0, 0, 0x10, 0x88}), V236);
    CHECK(b.state == MotorState::Off && b.errors == 0x88);
    CHECK(state1(frame({0x9a}), V236).state == MotorState::On);
    CHECK(fault_name(V236, 5) != fault_name(V240, 5));
    auto phases = state3(frame({0x9d, 0xfe, 255, 255, 0, 0x80, 0x34, 0x12}));
    CHECK(phases.temperature == -2 && phases.ia == -1 && phases.ib == -32768 && phases.ic == 0x1234);
    auto enc = encoder(frame({0x90, 0, 1, 2, 3, 4, 5, 6}), V236);
    CHECK(enc.corrected == 0x201 && enc.raw == 0x403 && enc.offset == 0x605);
    CHECK(encoder(frame({0x90, 1, 0, 0, 1, 2, 3, 4}), V240).raw == 0x04030201);
    check(motion(0xa0, -999), {0xa0, 0, 0, 0, 0xae, 0xfc});
    check(motion(0xa1, 2200), {0xa1, 0, 0, 0, 0, 8});
    check(motion(0xa2, -10000, -2), {0xa2, 0, 0xfe, 255, 0xf0, 0xd8, 255, 255});
    check(motion(0xa4, -1, 0x1234), {0xa4, 0, 0x34, 0x12, 255, 255, 255, 255});
    check(motion(0xa5, 0x12345, 0, 1), {0xa5, 1, 0, 0, 0x45, 0x23, 1});
    check(motion(0xa6, 0x12345, 300, 1), {0xa6, 1, 0x2c, 1, 0x45, 0x23, 1});
    check(motion(0xa7, -1), {0xa7, 0, 0, 0, 255, 255, 255, 255});
    check(motion(0xa8, -1, 300), {0xa8, 0, 0x2c, 1, 255, 255, 255, 255});
    check(runtime({32}, false), {0xc0, 32});
    check(runtime({30, -10}, true), {0xc1, 30, 0, 0, 0xf6, 255});
    check(runtime({38, -10}, true), {0xc1, 38, 0, 0, 0xf6, 255, 255, 255});
    check(runtime({10, 0, {1, 2, 300}}, true), {0xc1, 10, 1, 0, 2, 0, 44, 1});
    CHECK(decode_runtime(frame({0xc0, 30, 0, 0, 0xfe, 255})).limit == -2);
    CHECK(decode_runtime(frame({0xc1, 38, 0, 0, 0xfe, 255, 255, 255})).limit == -2);
    CHECK(decode_param(frame({0x40, 2, 0x37, 0, 0xf6}), V240).value() == -10);
    CHECK(decode_param(frame({0x40, 4, 0x8c, 0, 0xf6, 255}), V240).value() == -10);
    CHECK(decode_param(frame({0x40, 7, 0xa4, 0, 0, 0, 0x80, 0x3f}), V240).value() == 1);
    check(param(V240, {0x37, uint32_t(-1)}, true), {0x42, 2, 0x37, 0, 255});
    check(param(V236, {10}, false), {0x40, 5, 10});
    check(param(V236, {0xea, 500}, true), {0x42, 5, 0xea, 0, 0xf4, 1});
    check(param(V236, {0xe2, 0x10203}, true), {0x42, 5, 0xe2, 0, 3, 2, 1});
    check(param(V236, {0xa4}, false), {0x40, 0xa4});
    check(param(V236, {0xa8, 0, {10, 20, 30}}, true), {0x42, 0xa8, 10, 0, 20, 0, 30});
    check(request(0x44, V236), {0x44, 5, 0xfa});
    CHECK(decode_param(frame({0x44, 5, 1}), V236).status == Status::Ok);
    CHECK(decode_param(frame({0x44, 5}), V236).status == Status::SaveFail);
    auto cal = calibration(frame({0x18, 1, 2, 3, 4, 0xe8, 3, 0x11}), V236);
    CHECK(cal.done && cal.phase_seq == 1 && cal.value == 0x04030201 && cal.ratio == 1000);
    cal = calibration(frame({0x18, 1, 2, 3, 0xfe, 255, 1}), V240);
    CHECK(cal.done && cal.phase_seq == 1 && cal.value == 0x302 && cal.ratio == -2);
    CHECK(calibration(frame({0x1b, 2, 2}), V240).busy);
    CHECK(calibration(frame({0x18, 2, 2}), V240).busy);
    CHECK(parameters(V240).size() == 68 && product_info().size() == 29 && parameters(V236).size() == 12);
}
struct Bench {
    VirtualCanBus bus{0};
    std::unique_ptr<IDeviceDriver> driver;
    std::array<int, 256> count{};
    std::array<CanFrame, 256> last{};
    std::string summary;
    TxBusContext tx{[this](auto frames) {
        for (auto& f : frames) {
            CHECK(!f.fd && !f.brs && f.dlc == 8 && f.id == driver->claimed_tx_slots()[0].can_id);
            ++count[f.data[0]];
            last[f.data[0]] = f;
            if (auto reply = bus.transmit(f))
                CHECK(driver->on_rx_frame(*reply, summary));
        }
        return true;
    }};
    explicit Bench(uint8_t id, LingKongSeries series)
        : driver(make_lingkong_family()->create("LK", LingKongBindConfig{id, series})) {
        summary.reserve(128);
        tick(110);
        CHECK(state()->synced && driver->desired_tick_us() == 20000);
    }
    auto state() const -> std::shared_ptr<const LingKongState> {
        return std::static_pointer_cast<const LingKongState>(driver->snapshot());
    }
    void tick(int n = 1) {
        while (n--) {
            bus.advance(.005);
            driver->tick(.005, tx);
            CHECK(tx.flush());
        }
    }
    void cmd(LingKongCommand c) { CHECK(driver->apply_command(c, tx) && tx.flush()); }
    void enable(bool on = true) {
        CHECK(driver->set_enabled(on, tx) && tx.flush());
        tick();
        CHECK(driver->enabled() == on && state()->verified == on);
    }
};
void parameters(Bench& b, bool old) {
    b.cmd(LingKongReadAllParams{});
    auto before = thread_new_calls();
    b.tick(105);
    CHECK(thread_new_calls() == before);
    auto s = b.state();
    CHECK(!s->pending && s->last_status == lk::Status::Ok);
    for (auto& m : lk::parameters(s->detected_protocol))
        CHECK(s->params[m.id].type == m.type);
    if (!old)
        CHECK(s->chip_id[0] != 0 && s->device_type);
    for (auto sel : lk::selectors) {
        lk::Runtime v{sel, sel <= 12 ? 0 : 123, {12, 13, 14}};
        b.cmd(LingKongWriteRuntime{v});
        b.tick();
        b.cmd(LingKongReadRuntime{sel});
        b.tick();
        auto got = b.state()->runtime[sel];
        CHECK(sel <= 12 ? got.pid == v.pid : got.limit == v.limit);
    }
    uint16_t key = old ? 0xea : 0x8c;
    b.cmd(LingKongWriteParam{key, 700});
    b.tick();
    if (old) {
        b.cmd(LingKongWriteParam{0xa0, 0, {44, 55, 66}});
        b.tick();
    }
    b.cmd(LingKongSaveFlash{});
    b.tick();
    CHECK(b.state()->last_status == lk::Status::Ok);
    b.cmd(LingKongWriteParam{key, 400});
    b.tick();
    CHECK(b.state()->params[key].raw == 400);
    b.cmd(M::Reboot);
    b.tick();
    CHECK(b.state()->rebooting);
    b.tick(210);
    CHECK(b.state()->synced && b.count[7] == 1);
    b.cmd(LingKongReadParam{key});
    b.tick();
    CHECK(b.state()->params[key].raw == 700);
    if (old)
        CHECK(b.state()->runtime[10].pid.kd == 66);
    else
        CHECK(b.state()->runtime[30].limit == 700);
}
void motion(Bench& b, bool ms) {
    b.enable();
    b.cmd(Mode::TorqueOrPower);
    b.cmd(LingKongTarget{ms ? 900. : 1.});
    int op = ms ? 0xa0 : 0xa1;
    auto before = thread_new_calls();
    b.tick(1000);
    CHECK(thread_new_calls() == before && b.count[op] == 1000);
    auto s = b.state();
    CHECK(s->output > 0 && s->velocity > 0 && s->position > 1);
    CHECK(lk::u16(b.last[op], 4) == (ms ? 850 : 124));
    TelemetrySample sample;
    CHECK(b.driver->telemetry_stream()->latest(sample) && sample.flags == kTelemetryEnabled &&
          sample.has(5) && sample.values[6] == 24);
    b.cmd(Mode::Speed);
    b.cmd(LingKongTarget{-pi, 0, ms ? 400. : 2.});
    b.tick(250);
    CHECK(std::abs(b.state()->velocity + pi) < .02);
    CHECK(int32_t(lk::u32(b.last[0xa2], 4)) == -18000 * s->gear_ratio);
    CHECK(lk::u16(b.last[0xa2], 2) == (ms ? 400 : 248));
    b.cmd(Mode::MultiPos);
    b.cmd(LingKongTarget{-.5});
    b.tick(1300);
    CHECK(b.count[0xa3] && std::abs(b.state()->position + .5) < .01);
    b.cmd(LingKongTarget{.5, 2});
    b.tick(300);
    CHECK(b.count[0xa4] && std::abs(b.state()->position - .5) < .01);
    b.cmd(Mode::SinglePos);
    b.cmd(LingKongTarget{1});
    b.tick(250);
    CHECK(b.count[0xa5] && std::abs(b.state()->position - 1) < .01);
    b.cmd(LingKongTarget{.25, 3, 0, 1});
    b.tick(300);
    CHECK(b.count[0xa6] && std::abs(b.state()->position - .25) < .01);
    b.cmd(Mode::Increment);
    b.cmd(LingKongStepIncrement{.5});
    b.tick(250);
    CHECK(b.count[0xa7] == 1 && std::abs(b.state()->position - .75) < .01);
    b.cmd(LingKongStepIncrement{-.5, 2});
    b.tick(300);
    CHECK(b.count[0xa8] == 1 && b.count[0xa7] == 1 && std::abs(b.state()->position - .25) < .01);
    b.cmd(LingKongStop{});
    CHECK(!b.driver->enabled() && b.driver->disarmed_reason() == "已停止 (0x81)" && b.count[0x81]);
    b.enable();
    b.enable(false);
    CHECK(b.count[0x80]);
}
void virtual_motors() {
    Bench mf(1, MfMhf), mg(2, Mg), ms(3, Ms);
    auto a = mf.state(), b = mg.state(), c = ms.state();
    CHECK(a->detected_protocol == V240 && a->driver_name == "DF70C7-V2.40" &&
          a->motor_name == "MF9015-18bit-CAN");
    CHECK(a->hw_version == 240 && a->motor_version == 300 && a->fw_version == 240 && !a->brake_supported);
    CHECK(b->detected_protocol == V240 && b->driver_name == "DG40C7-V2.40" &&
          b->motor_name == "MG4010E-i10B");
    CHECK(b->gear_ratio == 10 && b->i_scale_a_per_lsb == 33. / 4096 && b->brake_supported &&
          !b->brake_released);
    CHECK(c->detected_protocol == V236 && ms.count[0x40] == 3);
    check(ms.last[0x40], {0x40, 3, 0x42, 0xe0});
    mg.cmd(LingKongBrake{1});
    mg.tick();
    CHECK(mg.state()->brake_released);
    mf.cmd(LingKongReadParam{0xe020});
    mf.tick();
    CHECK(mf.state()->motor_name == "MF9015-18bit-CAN");
    CHECK(!mf.driver->apply_command(LingKongCommand{LingKongWriteParam{0, 256}}, mf.tx));
    CHECK(!mf.driver->apply_command(LingKongCommand{LingKongWriteParam{0xa4, 1}}, mf.tx));
    mf.cmd(LingKongWriteParam{0x37, uint32_t(-20)});
    mf.tick();
    CHECK(mf.state()->params[0x37].value() == -20);
    motion(mf, false);
    motion(mg, false);
    motion(ms, true);
    mg.cmd(LingKongBrake{0});
    mg.tick();
    CHECK(!mg.state()->brake_released);
    for (auto p : {&mf, &mg, &ms}) {
        p->cmd(LingKongReadEncoder{});
        p->tick();
        CHECK(p->state()->encoder.corrected);
        p->cmd(M::ReadSingle);
        p->tick();
        CHECK(p->state()->single_angle_001deg);
        p->cmd(M::SaveZero);
        p->tick();
        CHECK(p->state()->encoder.offset);
        p->cmd(M::RamZero);
        p->tick(25);
        CHECK(std::abs(p->state()->position) < .001);
        p->cmd(M::ClearTurns);
        p->tick();
        CHECK(p->state()->multi_angle_001deg == 0);
        p->cmd(M::Align);
        p->tick();
        CHECK(p->state()->calibration.done && p->state()->calibration.ratio == 1000);
        if (p != &ms) {
            p->cmd(M::Linearize);
            p->tick();
            CHECK(p->state()->calibration.done);
            p->cmd(M::ReadPhases);
            p->tick();
            CHECK(p->state()->state3.temperature == 28);
        }
        p->enable();
        auto id = p->state()->binding.node_id;
        CHECK(p->bus.inject_lingkong_fault(id, 0x820));
        auto off = p->count[0x80];
        p->tick(50);
        CHECK(p->driver->faulted() && !p->driver->enabled() && p->count[0x80] == off + 1);
        CHECK(p->driver->disarmed_reason() == "电机故障已保护" && !p->driver->set_enabled(true, p->tx));
        CHECK(p->state()->state1.errors == (p == &ms ? 0x20 : 0x820));
        p->cmd(LingKongClearFaults{});
        p->tick();
        CHECK(!p->driver->faulted());
    }
    mg.cmd(M::Realign);
    mg.tick();
    CHECK(mg.state()->calibration.done && mg.count[0x20] == 1);
    parameters(mg, false);
    parameters(ms, true);
}
void timing() {
    Bench b(1, MfMhf);
    b.count = {};
    b.tick(200);
    CHECK(b.count[0x9c] == 50 && b.count[0x92] == 10 && b.count[0x9a] == 5);
    int sent = 0;
    TxBusContext tx([&](auto frames) {
        sent += frames.size();
        return true;
    });
    b.cmd(M::Align);
    auto run = [&](int n) {
        while (n--) {
            b.driver->tick(.005, tx);
            CHECK(tx.flush());
        }
    };
    run(3000);
    CHECK(sent == 1 && b.state()->calibrating && !b.driver->set_enabled(true, tx));
    run(2);
    CHECK(sent == 1 && !b.state()->calibrating && b.state()->last_status == lk::Status::Timeout);
    b.cmd(M::Linearize);
    run(1);
    CHECK(b.driver->on_rx_frame(frame({0x1b, 2, 2}), b.summary));
    CHECK(!b.state()->calibrating && b.state()->last_status == lk::Status::Busy);
    b.cmd(LingKongReadRuntime{10});
    run(61);
    CHECK(sent == 5 && !b.state()->pending && b.state()->last_status == lk::Status::Timeout);
    b.cmd(LingKongConfig{.control_period_us = 1000, .manual_gear_ratio = 2});
    b.cmd(LingKongSyncEssentials{});
    b.tick(45);
    CHECK(b.state()->gear_ratio == 2);
    b.enable();
    CHECK(b.driver->desired_tick_us() == 1000);
    b.driver->disarm("E-stop", true, b.tx);
    CHECK(b.tx.flush() && b.count[0x80] == 1 && !b.driver->enabled());
}
void discovery() {
    auto& reg = default_device_registry();
    auto family = reg.find("lingkong");
    CHECK(family && family->display_name() == "翎控 LingKong");
    std::vector<DiscoveryCandidate> seen;
    auto f = frame({0x9c, 35, 1});
    f.extended = true;
    f.id = 0x1bf;
    reg.probe_rx(f, seen);
    reg.probe_rx(f, seen);
    CHECK(seen.size() == 1 && seen.front().family_id == "lingkong");
    auto d = family->create("test", seen.front().bind_config);
    CHECK(family->matches_candidate(*d, seen.front()));
    CHECK(d->claimed_tx_slots()[0].can_id == 0x17f && d->claimed_rx_ids()[0] == 0x1bf);
    TxBusContext tx([](auto frames) {
        CHECK(frames.size() == 1 && frames.front().extended && frames.front().id == 0x17f);
        check(frames.front(), {0x40, 3, 0x42, 0xe0});
        return true;
    });
    d->tick(.005, tx);
    CHECK(tx.flush());
    std::string text;
    CHECK(reg.decode_frame_summary(f, text) && text.contains("LingKong") &&
          reg.decode_frame_detail(f).contains("编码器"));
    f.fd = true;
    CHECK(!d->on_rx_frame(f, text));
    VirtualCanBus bus;
    auto send = [&](CanFrame req) {
        req.id = 0x141;
        return bus.transmit(req);
    };
    CHECK(send(lk::param(V240, {2, 1}, true)) && send(lk::param(V240, {8, 1}, true)));
    CHECK(send(lk::request(0x44)) && !send(lk::request(7)));
    CHECK(!send(lk::request(0x9c)));
    f = lk::request(0x9c);
    f.extended = true;
    auto r = send(f);
    CHECK(r && r->id == 0x181 && r->extended);
}
void lifecycle() {
    for (auto version : {V236, V240}) {
        auto d = make_lingkong_family()->create("explicit", LingKongBindConfig{1, MfMhf, version});
        unsigned probes = 0, off = 0;
        TxBusContext tx([&](auto frames) {
            for (auto& f : frames) {
                probes += f.data[0] == 0x40;
                off += f.data[0] == 0x80;
            }
            return true;
        });
        d->tick(.005, tx);
        CHECK(tx.flush());
        CHECK(probes == unsigned(version == V240));
        d->on_disconnect();
        CHECK(!d->desired_tick_us() && !d->set_enabled(true, tx));
        d->on_reconnect();
        d->tick(.005, tx);
        CHECK(tx.flush());
        CHECK(probes == 2 * unsigned(version == V240));
        std::string summary;
        CHECK(d->on_rx_frame(frame({0x92, 0xf0, 0xd8, 255, 255, 255, 255, 255}), summary));
        auto position = [&] {
            return std::static_pointer_cast<const LingKongState>(d->snapshot())->position;
        };
        CHECK(std::abs(position() + 100 * pi / 180) < 1e-10);
        CHECK(d->on_rx_frame(frame({0x9c, 25, 0, 0, 0, 0, 0xfe, 0xff}), summary));
        double x = position();
        CHECK(d->on_rx_frame(frame({0x9c, 25, 0, 0, 0, 0, 2, 0}), summary));
        CHECK(std::abs(position() - x - 8 * pi / 65536) < 1e-10);
        CHECK(d->on_rx_frame(frame({0x9c, 25, 0, 0, 0, 0, 0xfe, 0xff}), summary));
        CHECK(std::abs(position() - x) < 1e-10);
    }
    Bench b(1, MfMhf);
    b.cmd(Mode::MultiPos);
    CHECK(b.driver->on_rx_frame(frame({0x92, 0xf0, 0xd8, 255, 255, 255, 255, 255}), b.summary));
    int verifies = 0, off = 0;
    TxBusContext drop([&](auto frames) {
        for (auto& f : frames) {
            CHECK(f.data[0] == 0x88 || f.data[0] == 0x9a || f.data[0] == 0x80);
            verifies += f.data[0] == 0x9a;
            off += f.data[0] == 0x80;
        }
        return true;
    });
    CHECK(b.driver->set_enabled(true, drop) && drop.flush());
    CHECK(std::abs(b.state()->multi_pos_target_rad + 100 * pi / 180) < 1e-10);
    CHECK(std::abs(b.state()->single_pos_target_rad - 260 * pi / 180) < 1e-10);
    for (int i = 0; i < 61; ++i) {
        b.driver->tick(.005, drop);
        CHECK(drop.flush());
    }
    CHECK(!b.driver->enabled() && verifies == 3 && off == 1);
}
void session() {
    CHECK(!lingkong_binding_error({}, {0}).empty() && !lingkong_binding_error({}, {64}).empty());
    CHECK(!lingkong_binding_error({}, {33, MfMhf, V236}).empty());
    DeviceInstanceSnapshot dev;
    dev.family_id = "damiao";
    auto dm = std::make_shared<DamiaoState>();
    dev.state = dm;
    dm->pending_addresses[0] = {0x41, 0x182};
    CHECK(!lingkong_binding_error({&dev, 1}, {1}).empty());
    CHECK(!lingkong_binding_error({&dev, 1}, {2, Mg, V240, true}).empty());
    auto usb = std::make_shared<VirtualUsbTransport>();
    CanopySession s(usb);
    auto id = s.bind_device("lingkong", "MF", LingKongBindConfig{});
    CHECK(id && !s.bind_device("lingkong", "same", LingKongBindConfig{}));
    CHECK(!s.bind_device("damiao", "TX", DamiaoBindConfig{DeviceProfile::damiao_default(), 0x41, 17}));
    CHECK(!s.bind_device("damiao", "RX", DamiaoBindConfig{DeviceProfile::damiao_default(), 1, 0x141}));
    CHECK(s.send_device_command(id, LingKongCommand{Mode::Speed}));
    CHECK(s.send_device_command(id, LingKongCommand{LingKongConfig{2000}}));
    auto state = [&] {
        return std::static_pointer_cast<const LingKongState>(s.snapshot().devices.front().state);
    };
    CHECK(state()->mode == Mode::Speed && state()->binding.config.control_period_us == 2000);
    CHECK(!s.send_device_command(id, LingKongCommand{LingKongSaveFlash{}}));
    CHECK(s.connect("virtual://wispcan-fd", {.fd = true}));
    eventually([&] { return state()->synced; });
    CHECK(s.set_device_enabled(id, true));
    CHECK(s.send_device_command(id, LingKongCommand{LingKongTarget{2}}));
    eventually([&] { return state()->verified && state()->velocity > 1; });
    CHECK(s.set_device_enabled(id, false));
}
} // namespace
int main() try {
    golden();
    virtual_motors();
    timing();
    discovery();
    lifecycle();
    session();
}
TEST_END
