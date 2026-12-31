#include "canopy/devices/cubemars.h"
#include "canopy/session.h"
#include "check.h"
#include <algorithm>
#include <cmath>

std::size_t thread_new_calls() noexcept;
using namespace canopy;
namespace {
using enum cm::Packet;
using Mode = CubeMarsControlMode;
using Proto = CubeMarsProtocol;

void check_bytes(const CanFrame& f, uint32_t id, std::initializer_list<uint8_t> bytes, bool ext = true,
                 bool fd = false) {
    CHECK(f.id == id && f.extended == ext && f.fd == fd && f.dlc == bytes.size() && !f.rtr && !f.error);
    size_t i = 0;
    for (uint8_t b : bytes)
        CHECK(f.data[i++] == b);
}

// Golden byte vectors verified directly against AK V4 manual (V1.0.0) §2.4.1 (AK10-9, ID 0x68).
void golden() {
    auto ak10 = cm::preset(CubeMarsModel::AK10_9).limits;
    check_bytes(cm::duty(0x68, 0.2), 0x0068, {0x00, 0x00, 0x4E, 0x20});
    check_bytes(cm::duty(0x68, -0.2), 0x0068, {0xFF, 0xFF, 0xB1, 0xE0});
    check_bytes(cm::current(0x68, -4.0), 0x0168, {0xFF, 0xFF, 0xF0, 0x60});
    check_bytes(cm::current(0x68, 4.0), 0x0168, {0x00, 0x00, 0x0F, 0xA0});
    check_bytes(cm::brake(0x68, 4.0), 0x0268, {0x00, 0x00, 0x0F, 0xA0});
    check_bytes(cm::rpm(0x68, 5000.0), 0x0368, {0x00, 0x00, 0x13, 0x88});
    check_bytes(cm::rpm(0x68, -5000.0), 0x0368, {0xFF, 0xFF, 0xEC, 0x78});
    check_bytes(cm::position_deg(0x68, 600.0), 0x0468, {0x00, 0x5B, 0x8D, 0x80});
    check_bytes(cm::position_deg(0x68, -600.0), 0x0468, {0xFF, 0xA4, 0x72, 0x80});
    check_bytes(cm::set_origin(0x68, false), 0x0568, {0x00});
    check_bytes(cm::set_origin(0x68, true), 0x0568, {0x01});
    check_bytes(cm::pos_speed_deg(0x68, 1000.0, 10000.0, 10000.0), 0x0668,
                {0x00, 0x98, 0x96, 0x80, 0x03, 0xE8, 0x03, 0xE8});
    check_bytes(cm::pos_speed_deg(0x68, -1000.0, -10000.0, -10000.0), 0x0668,
                {0xFF, 0x67, 0x69, 0x80, 0xFC, 0x18, 0xFC, 0x18});
    check_bytes(cm::disable(0x68), 0x0F68, {});

    // V3/V4 extended MIT exact manual vectors: Kp -> Kd -> P -> V -> T.
    check_bytes(cm::mit_v3(0x68, {6.0, 0.0, 2.0, 2.0, 0.0}, ak10), 0x0868,
                {0x01, 0x06, 0x66, 0xBD, 0x24, 0x7F, 0xF7, 0xFF});
    check_bytes(cm::mit_v3(0x68, {0.0, 0.0, 0.0, 0.0, 2.0}, ak10), 0x0868,
                {0x00, 0x00, 0x00, 0x7F, 0xFF, 0x7F, 0xF8, 0x4B});
    check_bytes(cm::mit_v3(0x68, {0.0, 0.0, 0.0, 0.0, 4.0}, ak10), 0x0868,
                {0x00, 0x00, 0x00, 0x7F, 0xFF, 0x7F, 0xF8, 0x97});
    auto decoded = cm::decode_mit_v3(cm::mit_v3(0x68, {6.0, -5.0, 20.0, 1.5, 4.0}, ak10), ak10);
    CHECK(std::abs(decoded.p_des - 6.0) < 0.01 && std::abs(decoded.v_des + 5.0) < 0.05 &&
          std::abs(decoded.kp - 20.0) < 0.2 && std::abs(decoded.kd - 1.5) < 0.01 &&
          std::abs(decoded.t_ff - 4.0) < 0.05);

    // V2 legacy standard-frame MIT: P -> V -> Kp -> Kd -> T.
    check_bytes(cm::mit_v2_special(1, cm::V2Special::Enter), 1,
                {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFC}, false);
    auto v2f = cm::mit_v2(1, {1.5, -2.0, 10.0, 1.0, 2.5}, ak10);
    CHECK(!v2f.extended && v2f.id == 1 && v2f.dlc == 8);
    auto v2d = cm::decode_mit_v2(v2f, ak10);
    CHECK(std::abs(v2d.p_des - 1.5) < 0.01 && std::abs(v2d.t_ff - 2.5) < 0.05);

    // V3 0x10 frame config vs V4 0x10 param R/W/Save disambiguation.
    auto v3cfg = cm::v3_set_frame(0x68, 0x8000);
    check_bytes(v3cfg, 0x1068, {0, 0, 0, 0, 0, 0, 0x80, 0x00});
    CHECK(cm::is_v3_set_frame(v3cfg) && !cm::is_v4_param_frame(v3cfg));

    auto v4r = cm::v4_read_param(0x68, 0x03, true);
    check_bytes(v4r, 0x1068, {0xA0, 0x03, 0, 0, 0, 0, 0, 0}, true, true);
    auto v4w = cm::v4_write_param(0x68, 0x03, 1000, true);
    check_bytes(v4w, 0x1068, {0xA1, 0x03, 0, 0, 0, 0, 0x03, 0xE8}, true, true);
    auto v4s = cm::v4_save_params(0x68, true);
    check_bytes(v4s, 0x1068, {0xAA, 0, 0, 0, 0, 0, 0, 0}, true, true);
    CHECK(cm::decode_v4_param(v4w)->value == 1000);

    // V4 CAN FD 64-byte multi-motor frames (0x21 / 0x22 / 0x23).
    std::array<CubeMarsMit, 8> mit_slots{};
    mit_slots.fill({0.0, 0.0, 0.0, 0.0, 2.0});
    auto multi_mit = cm::canfd_multi_mit(0x10, mit_slots, ak10);
    CHECK(multi_mit.id == 0x2110 && multi_mit.extended && multi_mit.fd && multi_mit.dlc == 64);
    CHECK(multi_mit.data[0] == 0x00 && multi_mit.data[6] == 0xF8 && multi_mit.data[7] == 0x4B);
    CHECK(multi_mit.data[56] == 0x00 && multi_mit.data[62] == 0xF8 && multi_mit.data[63] == 0x4B);

    std::array<cm::MultiServoSlot, 8> srv_slots{};
    srv_slots.fill({SetRpm, 5000});
    auto multi_srv = cm::canfd_multi_servo(0x10, srv_slots);
    CHECK(multi_srv.id == 0x2210 && multi_srv.fd && multi_srv.dlc == 64);
    CHECK(multi_srv.data[0] == 0x03 && multi_srv.data[3] == 0x13 && multi_srv.data[4] == 0x88);

    std::array<cm::MultiPosSpdSlot, 8> ps_slots{};
    ps_slots.fill({1000.0, 10000.0, 10000.0});
    auto multi_ps = cm::canfd_multi_pos_spd(0x11, ps_slots);
    CHECK(multi_ps.id == 0x2311 && multi_ps.fd && multi_ps.dlc == 64);
    CHECK(multi_ps.data[0] == 0x00 && multi_ps.data[1] == 0x98 && multi_ps.data[6] == 0x03 &&
          multi_ps.data[7] == 0xE8);

    // Classic 8B, 0x2A 4B, and CAN FD 12B preset 1/2 feedback decoding.
    auto fb8 = cm::feedback_29_classic(0x68, 123.4, -2500.0, 3.25, 34, 0x77);
    auto d8 = cm::decode_feedback_29(fb8).value();
    CHECK(std::abs(d8.position_deg - 123.4) < 0.05 && d8.speed_erpm == -2500.0 &&
          std::abs(d8.current_a - 3.25) < 0.01 && d8.driver_temp_c == 34 && d8.error_code == 0x77);

    auto fb12_1 = cm::feedback_29_fd1(0x68, 4567.89, 1200.0, 2.5, 1.25, 35, 0);
    auto d12_1 = cm::decode_feedback_29(fb12_1, 0x0001).value();
    CHECK(d12_1.format == cm::FeedbackFormat::FdPreset1_12B &&
          std::abs(d12_1.position_deg - 4567.89) < 0.02 && std::abs(d12_1.input_current_a - 1.25) < 0.02);

    auto fb12_2 = cm::feedback_29_fd2(0x68, -987.65, -800.0, -1.5, -2, 42, 36, 0);
    auto d12_2 = cm::decode_feedback_29(fb12_2, 0x0002).value();
    CHECK(d12_2.format == cm::FeedbackFormat::FdPreset2_12B && d12_2.motor_temp_c == 42 &&
          d12_2.driver_temp_c == 36 && d12_2.input_current_a == -2);

    auto fb2a = cm::feedback_2a(0x68, 12345.67);
    CHECK(std::abs(*cm::decode_feedback_2a_deg(fb2a) - 12345.67) < 0.02);
    CHECK(cm::is_startup_2c(cm::startup_2c(0x68)));
}

void driver_v4_and_v3() {
    VirtualCanBus bus;
    auto family = default_device_registry().find("cubemars");
    CHECK(family && family->display_name() == "CubeMars");

    // V4 CAN FD node (#104).
    auto d = family->create("cm-v4", CubeMarsBindConfig{104, CubeMarsModel::AK40_10, {.protocol = Proto::V4}});
    d->configure_bus(true);
    auto state = [&] { return std::static_pointer_cast<const CubeMarsState>(d->snapshot()); };
    std::array<CanFrame, 16> sent{};
    size_t n{};
    std::string sum;
    sum.reserve(128);
    TxBusContext tx([&](auto frames) {
        for (auto& f : frames) {
            sent.at(n++) = f;
            bus.transmit(f, [&](const CanFrame& rx) { CHECK(d->on_rx_frame(rx, sum)); });
        }
        return true;
    });
    auto tick = [&](int count = 1, double dt = 0.005) {
        while (count--) {
            n = 0;
            d->tick(dt, tx);
            CHECK(tx.flush());
            bus.advance(dt);
        }
    };

    // Initial tick probes with 0x0F disable and gets 0x29 (err=0x77) anchor without faulting.
    tick(1);
    CHECK(n == 1 && cm::packet(sent[0]) == Disable && sent[0].fd);
    CHECK(state()->anchored && state()->disable_acked && !d->faulted());

    // V4 rejects V3-only SetV3Frame command.
    CHECK(!d->apply_command(CubeMarsCommand{CubeMarsSetV3Frame{0x8000}}, tx));

    // Read all 9 V4 parameters.
    CHECK(d->apply_command(CubeMarsCommand{CubeMarsReadAllParams{}}, tx));
    tick(9);
    CHECK(!state()->pending && state()->last_status == CubeMarsStatus::Ok);
    CHECK(state()->v4_params[0x00] == 104 && state()->v4_params[0x01] == 1 && state()->v4_params[0x02] == 10);

    // Enable 12B CAN FD preset 2 + 0x2A 4-byte position and save to Flash.
    CHECK(d->apply_command(CubeMarsCommand{CubeMarsWriteParam{0x05, 0x8002}}, tx));
    tick();
    CHECK(d->apply_command(CubeMarsCommand{CubeMarsSaveParams{}}, tx));
    tick();
    CHECK(cm::packet(sent[0]) == Config && sent[0].data[0] == uint8_t(cm::V4Op::Save));

    // MIT mode closed-loop tracking + zero heap allocation in steady state.
    CHECK(d->set_enabled(true, tx) && tx.flush());
    CHECK(d->apply_command(CubeMarsCommand{CubeMarsMit{1.2, 0.0, 6.0, 0.6, 0.0}}, tx));
    auto before_alloc = thread_new_calls();
    tick(200);
    CHECK(thread_new_calls() == before_alloc);
    CHECK(std::abs(state()->position_rad - 1.2) < 0.08);
    CHECK(state()->feedback_format == cm::FeedbackFormat::FdPreset2_12B && state()->has_2a_pos &&
          state()->has_motor_temp);

    // Position-speed servo mode (0x06).
    CHECK(d->apply_command(CubeMarsCommand{Mode::PosSpeed}, tx) && tx.flush());
    CHECK(!d->enabled());
    CHECK(d->set_enabled(true, tx) && tx.flush());
    CHECK(d->apply_command(CubeMarsCommand{CubeMarsPosSpeed{2.5, 10.0, 20.0}}, tx));
    tick(160);
    CHECK(std::abs(state()->position_rad - 2.5) < 0.15);

    // Velocity mode (0x03) & Current mode (0x01).
    CHECK(d->apply_command(CubeMarsCommand{Mode::Velocity}, tx) && tx.flush());
    CHECK(d->set_enabled(true, tx) && tx.flush());
    CHECK(d->apply_command(CubeMarsCommand{CubeMarsVelocity{8.0}}, tx));
    tick(100);
    CHECK(state()->velocity_rad_s > 6.5);

    // Fault injection triggers immediate protection stop.
    CHECK(bus.inject_cubemars_fault(104, 2)); // Over-current
    bus.poll_periodic(0.0, [&](const CanFrame& rx) {
        if (rx.extended && cm::drive_id(rx) == 104)
            CHECK(d->on_rx_frame(rx, sum));
    });
    CHECK(!d->enabled() && d->faulted() && d->fault_text() == "过流故障");
    tick();
    CHECK(n == 1 && cm::packet(sent[0]) == Disable);
    CHECK(bus.inject_cubemars_fault(104, 0));
    bus.poll_periodic(0.1, [&](const CanFrame& rx) {
        if (rx.extended && cm::drive_id(rx) == 104)
            CHECK(d->on_rx_frame(rx, sum));
    });
    CHECK(!d->faulted());

    // Set origin (temporary) resets position to 0.
    CHECK(d->apply_command(CubeMarsCommand{CubeMarsSetOrigin{false}}, tx));
    tick();
    CHECK(cm::packet(sent[0]) == SetOrigin && sent[0].data[0] == 0 && state()->position_rad == 0.0);

    // V3 node (#105): rejects V4 parameter commands, accepts V3 0x10 frame config, emits classic CAN 2.0.
    auto v3 = family->create("cm-v3", CubeMarsBindConfig{105, CubeMarsModel::AK40_10, {.protocol = Proto::V3}});
    v3->configure_bus(true); // Even on an FD bus, V3 must keep classic CAN 2.0 frames.
    auto v3_state = [&] { return std::static_pointer_cast<const CubeMarsState>(v3->snapshot()); };
    TxBusContext tx3([&](auto frames) {
        for (auto& f : frames) {
            CHECK(!f.fd);
            sent.at(n++) = f;
            bus.transmit(f, [&](const CanFrame& rx) { CHECK(v3->on_rx_frame(rx, sum)); });
        }
        return true;
    });
    n = 0;
    v3->tick(0.005, tx3);
    CHECK(tx3.flush() && v3_state()->anchored && v3_state()->disable_acked);
    CHECK(!v3->apply_command(CubeMarsCommand{CubeMarsReadAllParams{}}, tx3));
    CHECK(!v3->apply_command(CubeMarsCommand{CubeMarsSaveParams{}}, tx3));
    CHECK(v3->apply_command(CubeMarsCommand{CubeMarsSetV3Frame{0x8000}}, tx3));
    n = 0;
    v3->tick(0.005, tx3);
    CHECK(tx3.flush() && cm::is_v3_set_frame(sent[0]) && v3_state()->v3_frame_mask == 0x8000);
    CHECK(v3->set_enabled(true, tx3) && tx3.flush());
    CHECK(v3->apply_command(CubeMarsCommand{CubeMarsMit{0.8, 0.0, 5.0, 0.5, 0.0}}, tx3));
    for (int i = 0; i < 150; ++i) {
        n = 0;
        v3->tick(0.005, tx3);
        CHECK(tx3.flush());
        bus.advance(0.005);
    }
    CHECK(std::abs(v3_state()->position_rad - 0.8) < 0.08 && v3_state()->has_2a_pos);
}

void session_integration() {
    auto& reg = default_device_registry();
    std::vector<DiscoveryCandidate> seen;
    auto fb = cm::feedback_29_classic(104, 15.0, 0.0, 0.0, 28, 0);
    fb.source = FrameSource::Rx;
    reg.probe_rx(fb, seen);
    CHECK(seen.size() == 1 && seen[0].family_id == "cubemars");

    CanopySession s(std::make_shared<VirtualUsbTransport>());
    auto id = s.bind_device("cubemars", "AK40-10 V4",
                            CubeMarsBindConfig{104, CubeMarsModel::AK40_10, {.protocol = Proto::V4}});
    CHECK(id && !s.bind_device("cubemars", "dup", CubeMarsBindConfig{104}));
    // Offline preview mode & protocol switching.
    CHECK(s.send_device_command(id, CubeMarsCommand{Mode::Position}));
    CHECK(s.send_device_command(id, CubeMarsCommand{CubeMarsConfig{2000, Proto::V3}}));
    CHECK(s.send_device_command(id, CubeMarsCommand{CubeMarsConfig{5000, Proto::V4}}));
    CHECK(s.connect("virtual://wispcan-fd", {.fd = true}));
    auto snap_state = [&] {
        auto v = s.snapshot();
        auto it = std::ranges::find(v.devices, id, &DeviceInstanceSnapshot::instance_id);
        CHECK(it != v.devices.end());
        return std::static_pointer_cast<const CubeMarsState>(it->state);
    };
    eventually([&] { return snap_state()->anchored && snap_state()->bus_fd; });
    CHECK(s.set_device_enabled(id, true));
    CHECK(s.send_device_command(id, CubeMarsCommand{CubeMarsPosition{1.0}}));
    eventually([&] { return snap_state()->position_rad > 0.5; });
    CHECK(s.trigger_estop());
    eventually([&] { return !snap_state()->enabled; });
}
} // namespace

int main() try {
    golden();
    driver_v4_and_v3();
    session_integration();
}
TEST_END
