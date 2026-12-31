#include "canopy/devices/robstride.h"
#include "canopy/devices/lingkong.h"
#include "canopy/session.h"
#include "check.h"
#include <algorithm>

std::size_t thread_new_calls() noexcept;
using namespace canopy;
namespace {
using enum rs::Comm;
using Mode = RobStrideControlMode;
using Bytes = std::array<uint8_t, 8>;
void check(const CanFrame& f, uint32_t id, Bytes data = {}) {
    CHECK(f.id == id && f.dlc == 8 && f.extended && !f.fd && !f.brs && !f.rtr && !f.error);
    CHECK(std::equal(data.begin(), data.end(), f.data.begin()));
}
void golden() {
    using namespace rs;
    VirtualCanBus bus;
    auto get = request(GetDeviceId, 253, 127);
    check(get, 0xfd7f);
    auto uid = bus.transmit(get).value();
    check(uid, 0x7ffe, {5, 0, 'E', 'L', 5, 0, 0, 127});
    auto mit = motion(127, {-12.57, 50, 250, 0, 0}, {});
    check(mit, 0x0180007f, {0, 0, 255, 255, 128, 0, 0, 0});
    auto m = decode_motion(mit, {});
    CHECK(m.p_des == -12.57 && m.v_des == 50 && std::abs(m.kp - 250) < .01 && m.kd == 0 &&
          std::abs(m.t_ff) < .001);
    CHECK(float_to_u16(-100, -1, 1) == 0 && float_to_u16(100, -1, 1) == 65535);
    for (auto op : {Feedback, ActiveReport}) {
        auto f = feedback(op, 127, 253, {12.57, 0, -6, 30.1, 2, 0x25}, {});
        check(f, op == Feedback ? 0x02a57ffd : 0x18a57ffd, {255, 255, 128, 0, 0, 0, 1, 45});
        auto r = decode_feedback(f, {}).value();
        CHECK(r.mode_state == 2 && r.fault6 == 0x25 && r.position == 12.57 && r.torque == -6 &&
              r.temp_c == 30.1);
        CHECK(sender(f) == 127 && target(f) == 253 && extra(f) == 0xa57f);
    }
    check(request(Enable, 253, 127), 0x0300fd7f);
    check(request(Stop, 253, 127), 0x0400fd7f);
    check(request(Stop, 253, 127, 1), 0x0400fd7f, {1});
    auto ver = version_request(253, 127);
    check(ver, 0x0400fd7f, {0, 0xc4});
    auto fw = bus.transmit(ver).value();
    check(fw, 0x02007ffd, {0, 0xc4, 0x56, 1, 0, 6, 1});
    CHECK(is_version(fw) && !decode_feedback(fw, {}));
    fw.data[2] = 0x55;
    CHECK(!is_version(fw) && decode_feedback(fw, {}));
    check(request(SetZero, 253, 127), 0x0600fd7f, {1});
    check(read_param(253, 127, 0x7005), 0x1100fd7f, {5, 0x70});
    auto rd = param_reply(127, 253, 0x701e, 30);
    check(rd, 0x11007ffd, {0x1e, 0x70, 0, 0, 0, 0, 0xf0, 0x41});
    CHECK(value(rd) == 30 && index(rd) == 0x701e && status(rd) == 0);
    check(bus.transmit(read_param(253, 127, 0x70ff)).value(), 0x11017ffd, {255, 0x70});
    for (uint8_t i : {5, 0x29, 0x2c, 0x2d}) {
        auto v = uint8_t(i == 5 ? 3 : 1);
        auto w = write_param(253, 127, 0x7000 + i, v);
        check(w, 0x1200fd7f, {i, 0x70, 0, 0, v});
        CHECK(value(w) == v);
    }
    check(write_param(253, 127, 0x7026, 0x1234), 0x1200fd7f, {0x26, 0x70, 0, 0, 0x34, 0x12});
    check(write_param(253, 127, 0x7028, 0x12345678), 0x1200fd7f, {0x28, 0x70, 0, 0, 0x78, 0x56, 0x34, 0x12});
    check(write_param(253, 127, 0x7006, -1.5), 0x1200fd7f, {6, 0x70, 0, 0, 0, 0, 0xc0, 0xbf});
    auto fault = fault_report(127, 253, {0x12345678, 0x90abcdef});
    check(fault, 0x15007ffd, {0x78, 0x56, 0x34, 0x12, 0xef, 0xcd, 0xab, 0x90});
    CHECK(decode_faults(fault).fault_mask == 0x12345678 && decode_faults(fault).warning_mask == 0x90abcdef);
    std::string text;
    describe_faults(text, 0, {0x143bf, 1});
    for (auto s : {"电机过温", "驱动芯片", "欠压", "过压", "B相", "C相", "未标定", "硬件识别", "位置初始化",
                   "堵转过载", "A相", "过温预警"})
        CHECK(text.contains(s));
    check(request(SaveParams, 253, 127), 0x1600fd7f, {1, 2, 3, 4, 5, 6, 7, 8});
    check(request(SetBaudrate, 253, 127, 3), 0x1700fd7f, {1, 2, 3, 4, 5, 6, 3, 0});
    check(request(ActiveReport, 253, 127, 1), 0x1800fd7f, {1, 2, 3, 4, 5, 6, 1, 0});
    check(request(SetProtocol, 253, 127, 2), 0x1900fd7f, {1, 2, 3, 4, 5, 6, 2, 0});
    auto change = request(SetCanId, 253, 127, 42);
    check(change, 0x072afd7f);
    check(bus.transmit(change).value(), 0x2afe, {5, 0, 'E', 'L', 5, 0, 0, 127});
    CHECK(!bus.transmit(get));
}

struct Bench {
    VirtualCanBus bus;
    std::unique_ptr<IDeviceDriver> d;
    std::string summary;
    std::array<CanFrame, 10> sent{};
    size_t n{}, reports{}, reads{}, controls{};
    double now{};
    TxBusContext tx{[this](auto frames) {
        for (auto& f : frames) {
            sent.at(n++) = f;
            reads += rs::comm(f) == ReadParam && rs::index(f) == 0x701c;
            controls += rs::comm(f) == OperationControl;
            auto result = bus.transmit(f);
            CHECK(result && d->on_rx_frame(*result, summary));
        }
        return true;
    }};
    explicit Bench(RobStrideBindConfig b = {}) : d(make_robstride_family()->create("test", b)) {
        summary.reserve(128);
        CHECK(!d->set_enabled(true, tx));
        tick(18);
        auto s = state();
        CHECK(s->synced && !s->pending && s->anchored && s->uid.back() == b.motor_id);
        CHECK(s->fw_version == "1.0.6.1" && s->vbus == 48 && s->params[0xb] == b.limits().t_max);
        for (auto i :
             {5, 0xb, 0x17, 0x18, 0x19, 0x1c, 0x1e, 0x1f, 0x20, 0x22, 0x24, 0x25, 0x26, 0x28, 0x29, 0x2e})
            CHECK(s->params[i]);
    }
    auto state() const -> std::shared_ptr<const RobStrideState> {
        return std::static_pointer_cast<const RobStrideState>(d->snapshot());
    }
    void poll() {
        bus.poll_periodic(now, [this](auto& f) {
            if (!f.extended)
                return;
            reports += rs::comm(f) == ActiveReport;
            CHECK(d->on_rx_frame(f, summary));
        });
    }
    void tick(int count = 1, double dt = .005) {
        while (count--) {
            n = 0;
            d->tick(dt, tx);
            CHECK(tx.flush());
            now += dt;
            bus.advance(dt);
            poll();
        }
    }
    void cmd(RobStrideCommand cmd, bool accept = true) {
        n = 0;
        CHECK(d->apply_command(cmd, tx) == accept);
        CHECK(tx.flush());
    }
    void enable(bool on = true) {
        n = 0;
        CHECK(d->set_enabled(on, tx) && tx.flush() && d->enabled() == on);
        CHECK(rs::comm(sent[n - 1]) == (on ? Enable : Stop));
    }
    void change(Mode mode) {
        bool armed = d->enabled();
        cmd(mode);
        CHECK(!d->enabled() && state()->pending == 2);
        if (armed) {
            CHECK(n == 1 && d->disarmed_reason() == "切换模式已自动失能");
            check(sent[0], 0x0400fd7f);
        }
        tick();
        check(sent[0], 0x1200fd7f, {5, 0x70, 0, 0, uint8_t(mode)});
        CHECK(!d->set_enabled(true, tx));
        tick();
        check(sent[0], 0x1100fd7f, {5, 0x70});
        CHECK(state()->params[5] == uint8_t(mode) && !state()->pending && state()->mode == mode);
    }
    void writes(std::initializer_list<uint16_t> ids) {
        tick();
        CHECK(n == ids.size());
        size_t i = 0;
        for (auto id : ids) {
            CHECK(rs::comm(sent[i]) == WriteParam && rs::index(sent[i]) == id);
            ++i;
        }
    }
    void steady(int count) {
        auto before = thread_new_calls();
        tick(count);
        CHECK(thread_new_calls() == before);
    }
};
void motion() {
    Bench b;
    b.steady(100);
    CHECK(!b.reports && b.reads == 2 && b.n == 3);
    for (size_t i = 0; i < b.n; ++i)
        CHECK(rs::comm(b.sent[i]) == ReadParam);
    b.enable();
    b.cmd(RobStrideMotion{13}, false);
    b.cmd(RobStrideMotion{1, 0, 8, 1, 0});
    b.steady(200);
    CHECK(b.controls == 200 && b.reads == 7 && std::abs(b.state()->position - 1) < .05);
    TelemetrySample t;
    CHECK(b.d->telemetry_stream()->latest(t) && t.valid_mask == 255 && t.values[6] == 48);
    b.cmd(RobStrideSetZero{});
    b.tick();
    CHECK(rs::comm(b.sent[0]) == SetZero && b.state()->motion.p_des == 0 && b.state()->position == 0);
    b.change(Mode::Current);
    b.enable();
    b.cmd(RobStrideCurrent{12}, false);
    b.cmd(RobStrideCurrent{1.5});
    b.writes({0x7006});
    b.steady(40);
    CHECK(b.state()->torque > .7 && b.state()->velocity > 1);
    b.change(Mode::Velocity);
    CHECK(b.state()->current.iq_ref == 0);
    b.enable();
    b.cmd(RobStrideVelocity{20, 6, 100});
    b.writes({0x7018, 0x7022, 0x700a});
    b.writes({0x700a});
    b.cmd(RobStrideVelocity{20, 7, 100});
    b.writes({0x7018, 0x700a});
    b.steady(420);
    CHECK(b.state()->velocity > 19 && b.state()->position > 35);
    b.change(Mode::PositionCSP);
    b.enable();
    CHECK(std::abs(b.state()->csp.p_des - b.state()->position) < .01);
    b.cmd(RobStrideCSP{30, 15});
    b.writes({0x7017, 0x7016});
    CHECK(rs::value(b.sent[1]) == 30);
    b.writes({0x7016});
    b.steady(450);
    CHECK(std::abs(b.state()->position - 30) < .05);
    b.cmd(RobStrideSetZero{});
    b.tick();
    CHECK(b.state()->position == 0 && b.state()->csp.p_des == 0);
    b.change(Mode::PositionPP);
    b.cmd(RobStrideSetZero{}, false);
    b.enable();
    b.cmd(RobStridePP{-3, 6, 30, 20});
    b.writes({0x7024, 0x7025, 0x702e, 0x7016});
    b.writes({0x7016});
    b.steady(300);
    CHECK(std::abs(b.state()->position + 3) < .05);
    b.enable(false);
    check(b.sent[0], 0x0400fd7f);
}
void maintenance() {
    Bench b({1, 253, RobStrideModel::RS00});
    CHECK(b.d->model() == "RS00" && b.state()->params[0x17] == 33);
    b.cmd(RobStrideWriteParam{0x7019, 0}, false);
    b.cmd(RobStrideWriteParam{0x7005, 4}, false);
    b.cmd(RobStrideWriteParam{0x7026, 1.5}, false);
    b.cmd(RobStrideWriteParam{0x701e, 30});
    b.tick(2);
    CHECK(b.state()->params[0x1e] == 30);
    b.cmd(RobStrideReadParam{0x701e});
    b.tick();
    CHECK(b.state()->last_status == RobStrideStatus::Ok);
    b.cmd(RobStrideSaveParams{});
    b.tick();
    CHECK(rs::comm(b.sent[0]) == SaveParams && !b.state()->pending);
    b.cmd(RobStrideReadAllParams{});
    b.tick(28);
    for (auto m : rs::parameters())
        CHECK(b.state()->params[m.index - 0x7000]);
    b.cmd(RobStrideSetBaudrate{2});
    b.tick();
    b.cmd(RobStrideSetProtocol{0});
    b.tick();
    b.cmd(RobStrideWriteParam{0x7026, 3});
    b.tick(2);
    b.cmd(RobStrideActiveReport{true});
    b.tick();
    CHECK(b.state()->active_report && !b.reports);
    b.steady(100);
    CHECK(b.reports == 25 && b.n == 1 && rs::index(b.sent[0]) == 0x701c);
    b.cmd(RobStrideActiveReport{false});
    b.tick(20);
    CHECK(!b.state()->active_report && b.reports == 25);
    b.enable();
    CHECK(b.bus.inject_robstride_fault(1, 0, 1));
    b.poll();
    CHECK(!b.d->faulted() && b.d->enabled());
    CHECK(b.bus.inject_robstride_fault(1, 0x14000, 1));
    b.poll();
    CHECK(!b.d->enabled() && b.d->faulted() && b.d->fault_text().contains("A相"));
    b.tick();
    CHECK(b.n == 1);
    check(b.sent[0], 0x0400fd01);
    CHECK(!b.d->set_enabled(true, b.tx));
    b.cmd(RobStrideClearFaults{});
    b.tick();
    check(b.sent[0], 0x0400fd01, {1});
    CHECK(!b.d->faulted() && !b.state()->fault_mask_32 && !b.state()->warning_mask_32);
    for (auto op : {Feedback, ActiveReport}) {
        b.enable();
        auto f = rs::feedback(op, 1, 253, {.mode_state = 2, .fault6 = 4}, {});
        CHECK(b.d->on_rx_frame(f, b.summary) && b.d->faulted() && !b.d->enabled());
        b.tick();
        check(b.sent[0], 0x0400fd01);
    }
}
void timing_and_failures() {
    Bench b;
    for (auto period : {999u, 50001u})
        b.cmd(RobStrideConfig{period}, false);
    b.cmd(RobStrideConfig{1000, RobStrideLimits{.t_max = 0}}, false);
    b.cmd(RobStrideConfig{1000, RobStrideLimits{.v_max = 33, .t_max = 17}});
    b.enable();
    CHECK(b.d->desired_tick_us() == 1000);
    b.cmd(RobStrideMotion{.v_des = 34}, false);
    b.cmd(RobStrideMotion{.t_ff = 17});
    b.tick(4, .00025);
    CHECK(b.controls == 1 && rs::extra(b.sent[0]) == 65535);
    b.tick(100, .001);
    CHECK(b.controls == 101);
    b.enable(false);
    b.cmd(RobStrideConfig{50000});
    b.enable();
    b.tick(100, .001);
    CHECK(b.controls == 103);
    b.enable(false);

    // No stale writes after a forced stop.
    b.cmd(RobStrideSetZero{});
    b.d->disarm("E-stop", true, b.tx);
    CHECK(b.tx.flush() && !b.state()->pending);
    b.tick();
    CHECK(!b.n);

    TxBusContext drop([](auto) { return true; });
    auto send = [&] {
        b.d->tick(.005, drop);
        CHECK(drop.flush());
    };
    auto rx = [&](const CanFrame& f) { return b.d->on_rx_frame(f, b.summary); };
    b.cmd(RobStrideSetCanId{42});
    send();
    auto wrong = rs::frame(GetDeviceId, 42, 254);
    CHECK(!rx(wrong) && b.state()->pending_id == 42);
    CHECK(b.d->claimed_tx_slots().front().can_id == 0x1f00007f);
    std::ranges::copy(b.state()->uid, wrong.data.begin());
    CHECK(rx(wrong) && !b.state()->pending && b.d->claimed_rx_ids().front() == 0x1e00002a);
    b.cmd(Mode::Velocity);
    send();
    auto version = rs::frame(Feedback, 42, 253);
    version.data = {0, 0xc4, 0x56, 1, 0, 6, 1};
    CHECK(rx(version) && b.state()->pending == 2);
    CHECK(rx(rs::feedback(Feedback, 42, 253, {}, {})));
    send();
    CHECK(rx(rs::param_reply(42, 253, 0x701c, 48)) && b.state()->pending == 1);
    CHECK(rx(rs::param_reply(42, 253, 0x7005, 3)));
    CHECK(b.state()->last_status == RobStrideStatus::Failed && !b.d->set_enabled(true, drop));

    // Firmware variants (e.g. EL05 FW 10.5.0.2) return status=1 for unsupported optional parameters
    // like 0x702C~0x702E; initial sync and ReadAllParams must still succeed and PP must skip 0x702E.
    VirtualCanBus partial_bus;
    auto partial = make_robstride_family()->create("partial", RobStrideBindConfig{});
    auto pstate = [&] { return std::static_pointer_cast<const RobStrideState>(partial->snapshot()); };
    std::vector<uint16_t> pp_writes;
    TxBusContext partial_tx([&](auto frames) {
        for (auto& f : frames) {
            if (rs::comm(f) == WriteParam)
                pp_writes.push_back(rs::index(f));
            auto reply = partial_bus.transmit(f);
            CHECK(reply);
            if (rs::comm(f) == ReadParam && rs::index(f) >= 0x702c)
                reply = rs::param_reply(127, 253, rs::index(f), std::nullopt);
            std::string sum;
            CHECK(partial->on_rx_frame(*reply, sum));
        }
        return true;
    });
    for (int i = 0; i < 18; ++i) {
        partial->tick(.005, partial_tx);
        CHECK(partial_tx.flush());
    }
    CHECK(pstate()->synced && !pstate()->pending && pstate()->last_status == RobStrideStatus::Ok);
    CHECK(!pstate()->params[0x2e] && pstate()->params[0x05] && pstate()->params[0x19]);
    CHECK(partial->apply_command(RobStrideCommand{RobStrideReadAllParams{}}, partial_tx));
    for (int i = 0; i < 28; ++i) {
        partial->tick(.005, partial_tx);
        CHECK(partial_tx.flush());
    }
    CHECK(!pstate()->pending && pstate()->last_status == RobStrideStatus::Ok);
    CHECK(!pstate()->params[0x2c] && !pstate()->params[0x2d] && !pstate()->params[0x2e]);
    CHECK(partial->apply_command(RobStrideCommand{Mode::PositionPP}, partial_tx));
    for (int i = 0; i < 2; ++i) {
        partial->tick(.005, partial_tx);
        CHECK(partial_tx.flush());
    }
    CHECK(partial->set_enabled(true, partial_tx) && partial_tx.flush());
    pp_writes.clear();
    partial->tick(.005, partial_tx);
    CHECK(partial_tx.flush());
    CHECK((pp_writes == std::vector<uint16_t>{0x7024, 0x7025, 0x7016}));
    CHECK(partial->set_enabled(false, partial_tx) && partial_tx.flush());

    // Failure on an essential sync parameter (e.g. 0x7005) must still fail sync.
    auto essential_fail = make_robstride_family()->create("fail", RobStrideBindConfig{});
    TxBusContext fail_tx([&](auto frames) {
        for (auto& f : frames) {
            auto reply = partial_bus.transmit(f);
            CHECK(reply);
            if (rs::comm(f) == ReadParam && rs::index(f) == 0x7005)
                reply = rs::param_reply(127, 253, 0x7005, std::nullopt);
            std::string sum;
            CHECK(essential_fail->on_rx_frame(*reply, sum));
        }
        return true;
    });
    for (int i = 0; i < 18; ++i) {
        essential_fail->tick(.005, fail_tx);
        CHECK(fail_tx.flush());
    }
    auto fstate = std::static_pointer_cast<const RobStrideState>(essential_fail->snapshot());
    CHECK(!fstate->synced && !fstate->pending && fstate->last_status == RobStrideStatus::Failed);
}
void discovery() {
    auto& reg = default_device_registry();
    auto family = reg.find("robstride");
    CHECK(family && family->display_name() == "灵足 RobStride");
    std::vector<DiscoveryCandidate> seen;
    auto f = rs::frame(GetDeviceId, 127, 254);
    reg.probe_rx(f, seen);
    CHECK(seen.size() == 1);
    auto feedback = rs::feedback(Feedback, 127, 0, {1, 2, 3, 42}, {});
    reg.probe_rx(feedback, seen);
    f = rs::feedback(ActiveReport, 127, 0, {1, 2, 3, 42}, {});
    reg.probe_rx(f, seen);
    CHECK(seen.size() == 1);
    auto d = family->create("discovery", seen[0].bind_config);
    CHECK(family->matches_candidate(*d, seen[0]));
    std::string out;
    CHECK(d->on_rx_frame(f, out) && out.contains("RobStride"));
    auto state = [&] { return std::static_pointer_cast<const RobStrideState>(d->snapshot()); };
    auto seq = d->telemetry_stream()->write_seq();
    auto ver = rs::frame(Feedback, 127, 0);
    ver.data = {0, 0xc4, 0x56, 1, 0, 6, 1};
    CHECK(d->on_rx_frame(ver, out) && state()->fw_version == "1.0.6.1" && state()->temp_c == 42);
    CHECK(d->telemetry_stream()->write_seq() == seq && reg.decode_frame_detail(ver).contains("1.0.6.1"));
    CHECK(reg.decode_frame_summary(f, out) && reg.decode_frame_detail(f).contains("温度"));
    CHECK(d->on_rx_frame(rs::param_reply(127, 0, 0x7019, 37.6), out));
    CHECK(d->on_rx_frame(rs::feedback(Feedback, 127, 0, {-12.5}, {}), out));
    CHECK(std::abs(state()->position - 37.78) < .001);
    CHECK(d->on_rx_frame(rs::feedback(ActiveReport, 127, 0, {12.5}, {}), out));
    CHECK(std::abs(state()->position - 37.64) < .001);
    CHECK(d->on_rx_frame(rs::param_reply(127, 0, 0x7019, -100), out) && state()->position == -100);
    CHECK(!d->on_rx_frame(rs::feedback(Feedback, 127, 253, {}, {}), out));
    f.extended = false;
    CHECK(!d->on_rx_frame(f, out));
    f.extended = f.fd = true;
    CHECK(!d->on_rx_frame(f, out));
    d->on_disconnect();
    CHECK(!d->desired_tick_us() && !state()->synced);
    d->on_reconnect();
    CHECK(state()->pending == 18);
    TxBusContext drop([](auto) { return true; });
    for (int i = 0; i < 80; ++i) {
        d->tick(.1, drop);
        CHECK(drop.flush());
    }
    CHECK(!state()->synced && !state()->pending && !d->set_enabled(true, drop));
}
void session() {
    CHECK(!robstride_binding_error({}, {0}).empty() && !robstride_binding_error({}, {254}).empty());
    CHECK(!robstride_binding_error({}, {1, 1}).empty() && !robstride_binding_error({}, {1, 254}).empty());
    CHECK(robstride_binding_error({}, {253, 0}).empty());
    CanopySession s(std::make_shared<VirtualUsbTransport>());
    auto a = s.bind_device("robstride", "A", RobStrideBindConfig{});
    auto b = s.bind_device("robstride", "B", RobStrideBindConfig{1, 253, RobStrideModel::RS00});
    CHECK(a && b && !s.bind_device("robstride", "duplicate", RobStrideBindConfig{1, 0}));
    CHECK(s.bind_device("lingkong", "LK", LingKongBindConfig{1}));
    auto device = [&](uint64_t id) {
        auto v = s.snapshot();
        return *std::ranges::find(v.devices, id, &DeviceInstanceSnapshot::instance_id);
    };
    auto state = [&](uint64_t id) {
        return std::static_pointer_cast<const RobStrideState>(device(id).state);
    };
    CHECK(s.send_device_command(a, RobStrideCommand{Mode::Velocity}));
    CHECK(s.send_device_command(a, RobStrideCommand{RobStrideConfig{2000, RobStrideLimits{.t_max = 7}}}));
    CHECK(state(a)->mode == Mode::Velocity && state(a)->binding.limits().t_max == 7);
    CHECK(!s.send_device_command(a, RobStrideCommand{RobStrideSaveParams{}}));
    CHECK(s.connect("virtual://wispcan-fd", {.fd = true}));
    eventually([&] { return state(a)->synced && state(b)->synced; });
    CHECK(!s.send_device_command(a, RobStrideCommand{RobStrideSetCanId{1}}));
    CHECK(!s.send_device_command(b, RobStrideCommand{RobStrideSetCanId{127}}));
    CHECK(s.send_device_command(a, RobStrideCommand{RobStrideSetCanId{42}}));
    CHECK(!s.send_device_command(b, RobStrideCommand{RobStrideSetCanId{42}}));
    eventually([&] { return state(a)->binding.motor_id == 42; });
    CHECK(device(a).claimed_tx_slots.front().can_id == 0x1f00002a &&
          device(a).claimed_rx_ids.front() == 0x1e00002a);
    CHECK(!s.bind_device("robstride", "conflict", RobStrideBindConfig{42}));
    CHECK(s.set_device_enabled(a, true));
    CHECK(s.send_device_command(a, RobStrideCommand{RobStrideVelocity{3, 4, 50}}));
    eventually([&] { return state(a)->velocity > 2 && state(a)->params[5] == 2; });
    CHECK(s.set_device_enabled(a, false));
}
void cybergear() {
    auto& reg = default_device_registry();
    auto family = reg.find("cybergear");
    CHECK(family && family->display_name() == "小米 CyberGear");
    CHECK(rs::cybergear_parameters().size() == 18);
    CHECK(rs::valid_mode(0, true) && rs::valid_mode(1, true) && rs::valid_mode(2, true) &&
          rs::valid_mode(3, true) && !rs::valid_mode(5, true));
    auto baud = rs::cybergear_baudrate_request(253, 2, 2);
    check(baud, 0x1600fd02, {2});
    CHECK(rs::is_cybergear_baudrate_request(baud));
    CHECK(!rs::is_cybergear_baudrate_request(rs::request(SaveParams, 253, 2)));
    std::string decoded;
    CHECK(reg.decode_frame_summary(baud, decoded) && decoded.contains("修改波特率 2"));
    auto rot = rs::write_param(253, 2, 0x701d, -3);
    check(rot, 0x1200fd02, {0x1d, 0x70, 0, 0, 0xfd, 0xff});
    CHECK(rs::value(rot) == -3);

    VirtualCanBus bus;
    auto d = family->create("cg", RobStrideBindConfig{2, 253, RobStrideModel::CyberGear});
    CHECK(d->family_id() == "cybergear" && d->model() == "CyberGear");
    auto state = [&] { return std::static_pointer_cast<const RobStrideState>(d->snapshot()); };
    std::array<CanFrame, 10> sent{};
    size_t n{};
    std::string sum;
    TxBusContext tx([&](auto frames) {
        for (auto& f : frames) {
            sent.at(n++) = f;
            auto r = bus.transmit(f);
            CHECK(r && d->on_rx_frame(*r, sum));
            CHECK(sum.starts_with("CyberGear #"));
        }
        return true;
    });
    auto tick = [&](int count = 1, double dt = .005) {
        while (count--) {
            n = 0;
            d->tick(dt, tx);
            CHECK(tx.flush());
            bus.advance(dt);
        }
    };
    tick(13);
    CHECK(state()->synced && !state()->pending && state()->anchored && state()->fw_version.empty());
    CHECK(state()->vbus == 24 && state()->params[0x1e] == 30 && state()->params[0x1f] == 1 &&
          state()->params[0x1d] == 0 && !state()->params[0x22] && !state()->params[0x24]);

    // Unsupported RobStride extensions must be rejected on CyberGear.
    CHECK(!d->apply_command(RobStrideCommand{Mode::PositionCSP}, tx));
    CHECK(!d->apply_command(RobStrideCommand{RobStrideSaveParams{}}, tx));
    CHECK(!d->apply_command(RobStrideCommand{RobStrideActiveReport{true}}, tx));
    CHECK(!d->apply_command(RobStrideCommand{RobStrideSetProtocol{1}}, tx));
    CHECK(!d->apply_command(RobStrideCommand{RobStrideReadParam{0x7024}}, tx));
    CHECK(!d->apply_command(RobStrideCommand{RobStrideWriteParam{0x7022, 10}}, tx));
    CHECK(!d->apply_command(RobStrideCommand{RobStrideWriteParam{0x7005, 5}}, tx));

    // ReadAllParams reads the 18 CyberGear registers, including signed int16 rotation (0x701D).
    CHECK(d->apply_command(RobStrideCommand{RobStrideReadAllParams{}}, tx));
    tick(18);
    CHECK(!state()->pending && state()->last_status == RobStrideStatus::Ok);
    for (auto& m : rs::cybergear_parameters())
        CHECK(state()->params[m.index - 0x7000]);
    CHECK(d->apply_command(RobStrideCommand{RobStrideWriteParam{0x701d, -3}}, tx));
    tick(2);
    CHECK(!state()->pending && state()->last_status == RobStrideStatus::Ok && state()->params[0x1d] == -3);

    // Velocity mode writes only 0x7018 + 0x700A (no 0x7022 acc_rad).
    CHECK(d->apply_command(RobStrideCommand{Mode::Velocity}, tx));
    tick(2);
    CHECK(state()->mode == Mode::Velocity && state()->params[5] == 2);
    CHECK(d->set_enabled(true, tx) && tx.flush());
    CHECK(d->apply_command(RobStrideCommand{RobStrideVelocity{10, 5, 0}}, tx));
    tick();
    CHECK(n == 2 && rs::index(sent[0]) == 0x7018 && rs::index(sent[1]) == 0x700a);
    tick(80);
    CHECK(state()->velocity > 8);

    // Position mode (run_mode = 1) writes 0x7017 limit_spd + 0x7016 loc_ref and permits SetZero.
    CHECK(d->apply_command(RobStrideCommand{Mode::PositionPP}, tx));
    CHECK(!d->enabled());
    tick(2);
    CHECK(state()->mode == Mode::PositionPP && state()->params[5] == 1);
    CHECK(d->apply_command(RobStrideCommand{RobStrideSetZero{}}, tx));
    tick();
    CHECK(rs::comm(sent[0]) == SetZero && state()->position == 0 && state()->csp.p_des == 0);
    CHECK(d->set_enabled(true, tx) && tx.flush());
    CHECK(d->apply_command(RobStrideCommand{RobStrideCSP{2.5, 12}}, tx));
    tick();
    CHECK(n == 2 && rs::index(sent[0]) == 0x7017 && rs::index(sent[1]) == 0x7016);
    tick(200);
    CHECK(std::abs(state()->position - 2.5) < .05);
    CHECK(d->set_enabled(false, tx) && tx.flush());

    // Type 22 baudrate modification returns Type 0 identity ACK on CyberGear.
    CHECK(d->apply_command(RobStrideCommand{RobStrideSetBaudrate{2}}, tx));
    tick();
    check(sent[0], 0x1600fd02, {2});
    CHECK(!state()->pending && state()->last_status == RobStrideStatus::Ok);

    // Fault report trips protection and ClearFaults recovers.
    CHECK(d->set_enabled(true, tx) && tx.flush());
    CHECK(bus.inject_robstride_fault(2, 0x14000, 0));
    bus.poll_periodic(0, [&](const CanFrame& f) {
        if (f.extended)
            CHECK(d->on_rx_frame(f, sum));
    });
    CHECK(!d->enabled() && d->faulted() && d->fault_text().contains("A相"));
    tick();
    check(sent[0], 0x0400fd02);
    CHECK(d->apply_command(RobStrideCommand{RobStrideClearFaults{}}, tx));
    tick();
    check(sent[0], 0x0400fd02, {1});
    CHECK(!d->faulted());

    // Session integration: ID conflict across robstride & cybergear, offline preview, and motion.
    CanopySession s(std::make_shared<VirtualUsbTransport>());
    auto cg = s.bind_device("cybergear", "小米 CyberGear #2", RobStrideBindConfig{2});
    CHECK(cg && !s.bind_device("robstride", "dup", RobStrideBindConfig{2}));
    CHECK(s.send_device_command(cg, RobStrideCommand{Mode::PositionPP}));
    CHECK(!s.send_device_command(cg, RobStrideCommand{Mode::PositionCSP}));
    CHECK(s.connect("virtual://wispcan-fd", {.fd = true}));
    auto cg_state = [&] {
        auto snap = s.snapshot();
        auto it = std::ranges::find(snap.devices, cg, &DeviceInstanceSnapshot::instance_id);
        CHECK(it != snap.devices.end());
        return std::static_pointer_cast<const RobStrideState>(it->state);
    };
    eventually([&] { return cg_state()->synced && cg_state()->vbus == 24; });
    CHECK(s.set_device_enabled(cg, true));
    CHECK(s.send_device_command(cg, RobStrideCommand{RobStrideCSP{1.5, 10}}));
    eventually([&] { return cg_state()->position > .5 && cg_state()->params[5] == 1; });
    CHECK(s.set_device_enabled(cg, false));
}
} // namespace
int main() try {
    golden();
    motion();
    maintenance();
    timing_and_failures();
    discovery();
    session();
    cybergear();
}
TEST_END
