#include "canopy/session.h"
#include "check.h"
#include <algorithm>
#include <limits>

std::size_t thread_new_calls() noexcept;
using namespace canopy;
namespace {
using Mode = DamiaoControlMode;
using Codec = DamiaoMitCodec;
uint32_t bits(float x) {
    return std::bit_cast<uint32_t>(x);
}
void golden() {
    Codec codec(DeviceProfile::damiao_default());
    auto check = [](CanFrame f, uint32_t id, std::initializer_list<uint8_t> bytes) {
        CHECK(f.id == id && f.dlc == bytes.size() && std::equal(bytes.begin(), bytes.end(), f.data.begin()));
    };
    auto mit = codec.encode_command(1, {3.14, 0, 2, 1, 0});
    check(mit, 1, {0xa0, 0x26, 0x7f, 0xf0, 0x10, 0x33, 0x37, 0xff});
    CHECK(std::abs(codec.decode_command(mit)->p_des - 3.14) < .001);
    auto pv = codec.encode_pos_vel(0x101, {10, -5});
    check(pv, 0x101, {0, 0, 32, 65, 0, 0, 160, 64});
    CHECK(codec.decode_pos_vel(pv)->v_des == 5);
    auto v = codec.encode_vel(0x201, {5});
    check(v, 0x201, {0, 0, 160, 64});
    CHECK(codec.decode_vel(v)->v_des == 5 && !codec.decode_vel(pv));
    auto fp = codec.encode_force_pos(0x301, {10, 5, .2});
    check(fp, 0x301, {0, 0, 32, 65, 244, 1, 208, 7});
    CHECK(codec.decode_force_pos(fp)->i_lim_pu == .2);
    for (unsigned i = 1; i <= 4; ++i) {
        uint8_t op = 251;
        for (auto a :
             {MotorAction::ClearError, MotorAction::Enable, MotorAction::Disable, MotorAction::SetZero}) {
            auto f = codec.special(mode_can_id(1, Mode(i)), a, true);
            check(f, (i - 1) * 256 + 1, {255, 255, 255, 255, 255, 255, 255, op++});
            CHECK(f.fd && f.brs && !codec.decode_command(f));
        }
    }
    for (unsigned i = 0; i < 16; ++i) {
        auto f = codec.encode_feedback(17, {uint8_t(i), 1}, true);
        CHECK(f.fd && f.brs && codec.decode_feedback(f)->status == i);
        bool fault = (i >= 3 && i <= 5) || (i >= 8 && i <= 14);
        CHECK(damiao_faulted_status(i) == fault && looks_like_damiao_feedback(f) == (i < 2 || fault));
    }
    check(codec.encode_param_read(0x234, 21), 2047, {52, 2, 51, 21, 0, 0, 0, 0});
    check(codec.encode_param_write(0x234, 21, bits(10)), 2047, {52, 2, 85, 21, 0, 0, 32, 65});
    auto save = codec.encode_param_save(0x234, true);
    check(save, 2047, {52, 2, 170, 1, 0, 0, 0, 0});
    save.dlc = 4;
    CHECK(codec.decode_param_reply(save)->esc_id == 0x234);
    save.data[2] = 51;
    CHECK(!codec.decode_param_reply(save));
}
struct Bench {
    std::unique_ptr<IDeviceDriver> d =
        make_damiao_family()->create("test", DamiaoBindConfig{DeviceProfile::damiao_default(), 1, 17, 1000});
    VirtualCanBus sim{0};
    std::string summary;
    CanFrame last{}, param{};
    bool silent{};
    unsigned sent{};
    TxBusContext tx{[this](std::span<const CanFrame> frames) {
        for (auto& f : frames) {
            ++sent;
            last = f;
            if (f.id == 0x7ff)
                param = f;
            if (!silent)
                sim.transmit(f, [this](const CanFrame& reply) { CHECK(d->on_rx_frame(reply, summary)); });
        }
        return true;
    }};
    Bench() {
        summary.reserve(128);
        d->configure_bus(true);
    }
    auto state() { return std::static_pointer_cast<const DamiaoState>(d->snapshot()); }
    void tick() {
        sim.advance(.001);
        d->tick(.001, tx);
        CHECK(tx.flush());
    }
    void enable(bool on) { CHECK(d->set_enabled(on, tx) && tx.flush()); }
    void cmd(DamiaoCommand c) { CHECK(d->apply_command(c, tx) && tx.flush()); }
    void drain() {
        for (int i = 0; i < 300 && d->desired_tick_us(); ++i)
            tick();
        CHECK(!d->desired_tick_us());
    }
};
void protocol() {
    Bench b;
    CHECK(!b.d->desired_tick_us() && b.d->claimed_tx_slots().size() == 4);
    auto stream = b.d->telemetry_stream();
    CanFrame f{.id = 17, .dlc = 8, .data = {1, 0, 51, 21, 0, 0, 200, 65}};
    CHECK(b.d->on_rx_frame(f, b.summary) && stream->write_seq() == 1);
    b.cmd(DamiaoReadParam{21});
    b.silent = true;
    b.tick();
    b.tick();
    f.data[3] = 22;
    CHECK(b.d->on_rx_frame(f, b.summary) && stream->write_seq() == 2);
    f.data[3] = 21;
    CHECK(b.d->on_rx_frame(f, b.summary) && stream->write_seq() == 2);
    CHECK(b.state()->profile.ranges.p_max == 25);
    b.silent = false;
    CHECK(b.sim.transmit(Codec::encode_param_write(1, 21, bits(25))));
    CHECK(!b.sim.transmit(Codec::encode_param_write(1, 59, bits(25))));
    CHECK(!b.sim.transmit(Codec::encode_param_write(1, 5, bits(25))));
    b.cmd(DamiaoSyncEssentials{});
    b.drain();
    auto s = b.state();
    CHECK(s->sync_state == DamiaoSyncState::Synced && s->param_op.completed == 11 &&
          s->profile.ranges.p_max == 25);
    Codec codec;
    codec.set_ranges(25, 30, 10);
    CHECK(b.d->on_rx_frame(codec.encode_feedback(17, {0, 1, 20}), b.summary));
    CHECK(std::abs(b.state()->telemetry->pos - 20) < .001);
    b.cmd(DamiaoReadAllParams{});
    auto before = thread_new_calls();
    b.drain();
    CHECK(thread_new_calls() == before);
    s = b.state();
    CHECK(s->all_params_loaded && s->param_op.completed == kDamiaoParamTable.size());
    for (auto& p : kDamiaoParamTable)
        CHECK(s->has_param(p.rid));
    b.cmd(DamiaoWriteParams{{{7, 0x42}, {8, 5}, {35, 9}, {21, bits(3)}}});
    b.drain();
    s = b.state();
    CHECK(s->tx_id == 5 && s->rx_id == 66 && s->fd_mode && b.d->claimed_tx_slots()[3].can_id == 0x305);
    CHECK(s->profile.soft_limits.p_max == 3 && b.last.fd && b.last.brs);
    b.cmd(DamiaoSaveFlash{});
    b.drain();
    CHECK(b.state()->param_op.flash_saved_seq == 1);
    CHECK(b.sim.transmit(Codec::encode_param_write(5, 21, bits(4))));
    b.sim.disarm();
    CHECK(b.sim.feedback(1).fd && b.sim.feedback(1).id == 66);
    b.cmd(DamiaoReadParam{21});
    b.drain();
    CHECK(b.state()->param_float(21) == 3);
    b.d->configure_bus(false);
    b.enable(true);
    CHECK(!b.last.fd && !b.last.brs);
    CHECK(!b.d->apply_command(DamiaoCommand{DamiaoSaveFlash{}}, b.tx));
    CHECK(!b.d->apply_command(DamiaoCommand{DamiaoWriteParams{{{10, 2}}}}, b.tx));
    CHECK(!b.sim.transmit(Codec::encode_param_write(5, 10, 2)));
    CHECK(!b.sim.transmit(Codec::encode_param_save(5)));
    b.silent = true;
    b.cmd(DamiaoSwitchMode{Mode::Vel});
    auto n = b.sent;
    b.drain();
    CHECK(!b.d->set_enabled(true, b.tx));
    CHECK(b.sent == n + 3 && b.state()->mode == Mode::Mit && !b.state()->param_op.last_error.empty());
    b.cmd(DamiaoSyncEssentials{});
    b.drain();
    CHECK(b.state()->sync_state == DamiaoSyncState::TimeoutFallback);
}
void address_ack() {
    Bench b;
    b.silent = true;
    b.cmd(DamiaoWriteParams{{{7, 0x22}}});
    b.tick();
    b.tick();
    auto ack = b.last;
    ack.id = 0x22;
    ack.fd = ack.brs = true;
    CHECK(b.d->on_rx_frame(ack, b.summary));
    CHECK(b.state()->rx_id == 0x22 && b.d->telemetry_stream()->write_seq() == 0);
    b.cmd(DamiaoSaveFlash{});
    b.tick();
    b.tick();
    ack = b.last;
    ack.id = 0x22;
    ack.dlc = 4;
    CHECK(b.d->on_rx_frame(ack, b.summary) && b.state()->param_op.flash_saved_seq == 1);
    Codec legacy;
    legacy.set_ranges(.5, 2, .5);
    legacy.set_ranges(25, 30, 10);
    CHECK(legacy.soft_limits().p_max == 1 && legacy.soft_limits().v_max == 3);
}
void priority_switch() {
    Bench b;
    b.enable(true);
    b.cmd(DamiaoReadAllParams{});
    b.silent = true;
    b.tick();
    b.tick();
    auto read = b.param;
    CHECK(b.last.id == 1); // keep-alive follows the read in this cycle
    CHECK(read.data[2] == 0x33);
    b.silent = false;
    b.cmd(DamiaoSwitchMode{Mode::Vel});
    CHECK(!b.d->enabled());
    auto seq = b.d->telemetry_stream()->write_seq();
    auto reply = b.sim.transmit(read);
    CHECK(reply && b.d->on_rx_frame(*reply, b.summary));
    CHECK(b.d->telemetry_stream()->write_seq() == seq);
    b.tick();
    b.tick();
    CHECK(b.last.data[2] == 0x55 && b.state()->mode == Mode::Vel);
    b.drain();
    CHECK(b.state()->all_params_loaded && b.state()->mode == Mode::Vel);
}
void session_path() {
    auto usb = std::make_shared<VirtualUsbTransport>();
    CanopySession session(usb);
    auto id =
        session.bind_device("damiao", "V1.3", DamiaoBindConfig{DeviceProfile::damiao_default(), 1, 17, 1000});
    auto state = [&] {
        return std::static_pointer_cast<const DamiaoState>(session.snapshot().devices.front().state);
    };
    auto cmd = [&](DamiaoCommand c) { return session.send_device_command(id, std::move(c)); };
    CHECK(id && cmd(DamiaoSwitchMode{Mode::ForcePos}));
    CHECK(state()->mode == Mode::ForcePos && !state()->mode_synced);
    CHECK(!session.bind_device("damiao", "ambiguous",
                               DamiaoBindConfig{DeviceProfile::damiao_default(), 0x11, 17}));
    CHECK(!session.bind_device("damiao", "overlap",
                               DamiaoBindConfig{DeviceProfile::damiao_default(), 0x101, 18}));
    CHECK(session.bind_device("damiao", "shared", DamiaoBindConfig{DeviceProfile::damiao_default(), 2, 17}));
    CHECK(session.connect("virtual://wispcan-fd", {.fd = true}));
    CHECK(usb->device()->bus_tx_count() == 0);
    CHECK(cmd(DamiaoSyncEssentials{}));
    eventually([&] { return state()->sync_state == DamiaoSyncState::Synced; });
    CHECK(state()->mode == Mode::Mit && state()->params[14].raw == 7018);
    CHECK(!cmd(DamiaoWriteParams{{{8, 2}}}));
    CHECK(cmd(DamiaoWriteParams{{{35, 9}}}));
    eventually([&] { return state()->fd_mode; });
    CHECK(cmd(DamiaoSwitchMode{Mode::Vel}));
    eventually([&] { return state()->mode == Mode::Vel; });
    CHECK(session.set_device_enabled(id, true));
    CHECK(cmd(DamiaoVelTarget{3}));
    auto stream = session.device_telemetry(id);
    auto seq = stream->write_seq();
    eventually([&] { return stream->write_seq() > seq + 100; });
    bool fd = false;
    for (auto& f : session.trace())
        if (f.source == FrameSource::HostTx && f.id == 0x201 && f.dlc == 4 && f.fd && f.brs)
            fd = true;
    CHECK(fd);
    CHECK(session.trigger_estop() && !state()->enabled);
    auto n = usb->device()->bus_tx_count();
    std::this_thread::sleep_for(10ms);
    CHECK(n == usb->device()->bus_tx_count());
}
void target_ranges() {
    Bench b;
    b.cmd(DamiaoSyncEssentials{});
    b.drain();
    auto select = [&](Mode mode) {
        b.cmd(DamiaoSwitchMode{mode});
        b.drain();
        b.enable(true);
    };
    b.enable(true);
    b.cmd(MotorTarget{50, -80, 0, 0, 20});
    auto s = b.state();
    auto& r = s->profile.ranges;
    CHECK(s->target.p_des == r.p_max && s->target.v_des == r.v_min && s->target.t_ff == r.t_max);
    b.cmd(MotorTarget{-50, 80, 0, 0, -20});
    CHECK(b.state()->target.p_des == r.p_min);

    select(Mode::PosVel);
    b.cmd(DamiaoPosVelTarget{50, -80});
    auto pv = Codec::decode_pos_vel(b.last);
    CHECK(pv && pv->p_des == 50 && pv->v_des == 80);
    select(Mode::Vel);
    b.cmd(DamiaoVelTarget{-80});
    auto vel = Codec::decode_vel(b.last);
    CHECK(vel && vel->v_des == -80);
    select(Mode::ForcePos);
    b.cmd(DamiaoForcePosTarget{-50, 150, 2});
    auto fp = Codec::decode_force_pos(b.last);
    CHECK(fp && fp->p_des == -50 && fp->v_lim == 100 && fp->i_lim_pu == 1);
    b.silent = true;
    b.cmd(DamiaoForcePosTarget{1e100, -1, -1});
    fp = Codec::decode_force_pos(b.last);
    CHECK(fp && fp->p_des == std::numeric_limits<float>::max() && !fp->v_lim && !fp->i_lim_pu);
}
void motion() {
    Bench b;
    b.cmd(DamiaoSyncEssentials{});
    b.drain();
    auto stream = b.d->telemetry_stream();
    CHECK(stream->channel_count() == 8);
    for (unsigned i = 1; i <= 4; ++i) {
        if (i > 1) {
            b.cmd(DamiaoSwitchMode{Mode(i)});
            CHECK(b.last.id == mode_can_id(1, Mode(i - 1)) && b.last.data[7] == 253 && !b.d->enabled());
            b.drain();
            CHECK(b.last.id == 2047 && b.last.data[3] == 10 && b.last.data[4] == i);
            auto s = b.state();
            CHECK(!s->enabled && s->mode == Mode(i) && s->mode_synced);
            CHECK(s->vel_target.v_des == 0 && s->target.v_des == 0 && s->target.t_ff == 0);
            CHECK(s->force_pos_target.p_des == s->telemetry->pos &&
                  s->pos_vel_target.p_des == s->telemetry->pos);
        }
        b.enable(true);
        CHECK(b.d->desired_tick_us() == 1000);
        switch (Mode(i)) {
        case Mode::Mit:
            b.cmd(MotorTarget{1, 0, 10, .5, 0});
            break;
        case Mode::PosVel:
            b.cmd(DamiaoPosVelTarget{-2, 5});
            break;
        case Mode::Vel:
            b.cmd(DamiaoVelTarget{4});
            break;
        case Mode::ForcePos:
            b.cmd(DamiaoForcePosTarget{-3, 5, .2});
            break;
        }
        b.tick();
        double start = b.state()->telemetry->pos;
        auto seq = stream->write_seq();
        auto before = thread_new_calls();
        for (int k = 0; k < 1000; ++k)
            b.tick();
        CHECK(thread_new_calls() == before);
        CHECK(stream->write_seq() == seq + 1000 && std::abs(b.state()->telemetry->pos - start) > .1);
        TelemetrySample sample;
        CHECK(stream->latest(sample) && sample.mode == i && sample.flags == kTelemetryEnabled);
        CHECK(sample.valid_mask == (i == 2 ? 0xdf : i == 3 ? 0xdd : 0xff));
    }
    b.enable(false);
    b.cmd(DamiaoWriteParams{{{9, 40}}});
    b.drain();
    b.enable(true);
    b.sim.advance(.01);
    CHECK(b.d->on_rx_frame(b.sim.feedback(1), b.summary) && b.d->faulted() && !b.d->enabled());
    CHECK(!b.d->desired_tick_us());
    b.cmd(DamiaoClearError{});
    CHECK(!b.d->faulted() && b.last.data[7] == 251 && b.d->disarmed_reason().empty());
}
} // namespace
int main() try {
    golden();
    protocol();
    target_ranges();
    motion();
    address_ack();
    priority_switch();
    session_path();
}
TEST_END
