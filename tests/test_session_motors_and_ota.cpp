#include "check.h"
#include "canopy/session.h"
#include "canopy/ota_image.h"
#include <algorithm>
#include <atomic>
#include <cmath>
using namespace canopy;
int main() try {
    const uint8_t vector[] = {'1', '2', '3', '4', '5', '6', '7', '8', '9'};
    CHECK(crc32_ieee(vector) == 0xcbf43926);
    auto image = build_synthetic_mcuboot_image(4, 3, 2, 1, 4097);
    CHECK(parse_mcuboot_image(image)->img_size == 4065);
    auto bad = image;
    bad[8] = 31;
    CHECK(!parse_mcuboot_image(bad));
    auto profile = DeviceProfile::dm4310();
    CHECK(profile.model == "DM4310");
    auto invalid = profile;
    invalid.soft_limits.kd_max = 100;
    try {
        invalid.validate();
        CHECK(false);
    } catch (const std::invalid_argument&) {
    }
    DamiaoMitCodec codec;
    auto bytes = codec.encode_command(1, {0, 0, 0, 0, 0});
    CHECK(bytes.data[0] == 0x80 && bytes.data[2] == 0x80 && bytes.data[6] == 8);
    CHECK(!codec.decode_command(codec.special(1, MotorAction::Enable)));
    auto cmd = codec.decode_command(codec.encode_command(1, {1, 2, 3, 4, 5}));
    CHECK(cmd && std::abs(cmd->p_des - 1) < 0.001 && std::abs(cmd->v_des - 2) < 0.01 &&
          std::abs(cmd->kp - 3) < 0.07 && std::abs(cmd->kd - 4) < 0.01 && std::abs(cmd->t_ff - 5) < 0.01);
    std::atomic_int callbacks{};
    auto transport = std::make_shared<VirtualUsbTransport>();
    auto d = transport->device();
    CanopySession session(transport);
    session.set_notify_callback([&] { ++callbacks; });
    const std::string id = "virtual://wispcan-fd";
    CHECK(session.connect(id, {.fd = true}));
    CHECK(session.identify_device(1500) && session.set_device_alias("Bench"));
    CHECK(session.snapshot().device_alias == "Bench" && !session.snapshot().is_wisp_native);
    CHECK(!session.set_device_alias(std::string(33, 'a')) && !session.sync_device_clock());
    CHECK(session.set_device_alias("") && session.snapshot().device_alias.empty());
    auto snap = [&] { return session.snapshot(); };
    eventually([&] { return snap().discovered_devices.size() == 3; });
    CHECK(d->bus_tx_count() == 0 && snap().mcu_scheduler);
    auto mid = session.bind_motor("M1", profile, 1, 0x11);
    CHECK(mid && !snap().motors[0].enabled && snap().motors[0].disarmed_reason.empty());
    CHECK(!session.set_motor_target(mid, {1, 0, 10, 1, 0}) && d->bus_tx_count() == 0);
    CHECK(session.set_motor_zero(mid) && session.set_motor_enabled(mid, true));
    CHECK(session.set_motor_target(mid, {8, 0, 99, 10, 0}));
    auto m = snap().motors[0];
    CHECK(m.target.p_des == 1 && m.target.kp == 20 && m.target.kd == 1);
    eventually([&] {
        auto t = snap().motors[0].telemetry;
        return t && t->status == 1 && t->pos > 0.4;
    });
    CHECK(session.configure_slot(2, {{.id = 0x301, .dlc = 1, .data = {23}}, 2000}));
    CHECK(session.control_slots(WISP_SCHED_START, 4));
    d->inject_rx_overruns(7);
    d->inject_rx_drop_every(5);
    eventually([&] {
        auto s = snap();
        return s.slots[2].tx_ok > 0 && s.diag.rx_overruns > 7 && s.sparkline.back().rx_fps > 0;
    });
    auto s = snap();
    CHECK(s.diag.sched_active_mask == 4 && s.diag.sched_tx_ok > 0);
    auto row =
        std::ranges::find(s.rows, FrameKey{0x301, false, FrameSource::McuSlot, 2}, &AggregatedFrameRow::key);
    CHECK(row != s.rows.end() && row->count == s.slots[2].tx_ok && row->period_ms == 2);
    auto rx = std::ranges::find(s.rows, FrameKey{0x11, false, FrameSource::Rx, -1}, &AggregatedFrameRow::key);
    CHECK(rx != s.rows.end() && row->latest.timestamp_us > 0);
    CHECK(std::abs(int64_t(row->latest.timestamp_us) - int64_t(rx->latest.timestamp_us)) < 1000000);
    for (auto& frame : session.trace())
        CHECK(frame.id != 0x301);
    d->inject_rx_drop_every(0);
    auto second = session.bind_motor("M2", profile, 2, 0x12);
    CHECK(second);
    auto before = d->bus_tx_count();
    CHECK(session.trigger_estop());
    s = snap();
    CHECK(!s.motors[0].enabled && !s.slots[2].active && s.estop_count == 1 && !s.diag.sched_active_mask);
    CHECK(s.motors[0].disarmed_reason == "急停已失能" && s.motors[1].disarmed_reason.empty());
    CHECK(d->bus_tx_count() >= before + 2);
    eventually([&] {
        auto t = snap().motors[0].telemetry;
        return t && t->status == 0;
    });
    eventually([&] {
        unsigned disabled = 0;
        for (const auto& frame : session.trace()) {
            if (frame.source == FrameSource::HostTx && (frame.id == 1 || frame.id == 2) && frame.dlc == 8 &&
                std::equal(profile.disable.begin(), profile.disable.end(), frame.data.begin()))
                disabled |= 1u << frame.id;
        }
        return disabled == 6;
    });
    before = d->bus_tx_count();
    std::this_thread::sleep_for(25ms);
    CHECK(d->bus_tx_count() == before);
    CHECK(session.set_motor_enabled(mid, true) && session.control_slots(WISP_SCHED_START, 4));
    d->simulate_usb_disconnect();
    eventually([&] { return !snap().connected; });
    CHECK(!snap().motors[0].enabled && !snap().motors[0].disarmed_reason.empty());
    before = d->bus_tx_count();
    d->simulate_usb_reconnect();
    CHECK(session.connect(id));
    std::this_thread::sleep_for(50ms);
    CHECK(!snap().motors[0].enabled && !snap().slots[2].active && d->bus_tx_count() == before);
    CHECK(!snap().motors[0].disarmed_reason.empty());
    CHECK(session.set_motor_enabled(mid, true) && session.set_motor_enabled(mid, false));
    CHECK(snap().motors[0].disarmed_reason.empty());
    CHECK(session.set_motor_enabled(mid, true));
    CHECK(!session.start_ota(bad, false, true) && snap().channel_started);
    CHECK(!session.start_ota(image, false, false) && snap().channel_started);
    d->gate().arm("ota_write_seq:3");
    CHECK(session.start_ota(image, false, true));
    CHECK(d->gate().wait_until_hit("ota_write_seq:3", 2s));
    s = snap();
    CHECK(s.ota_phase == OtaPhase::Uploading && s.ota_written == 576 && !s.channel_started);
    CHECK(!s.motors[0].enabled && s.motors[0].disarmed_reason == "升级已自动失能");
    session.abort_ota();
    eventually([&] { return snap().ota_phase == OtaPhase::Aborted; });
    CHECK(snap().ota_info.state == WISP_OTA_IDLE);
    CHECK(session.connect(id) && session.configure_slot(0, {{.id = 0x456}, 5000}) &&
          session.control_slots(WISP_SCHED_START, 1));
    CHECK(session.start_ota(image, false, true));
    eventually([&] { return snap().ota_phase == OtaPhase::Verified; }, 5s);
    s = snap();
    CHECK(s.connected && s.ota_info.slot0_ver.major == 4 && s.capabilities.fw_patch == 2 &&
          !s.ota_info.img_confirmed && !s.motors[0].enabled && !s.slots[0].active);
    CHECK(session.confirm_ota() && snap().device_info.img_confirmed);
    CHECK(callbacks > 1 && callbacks < 200);
    CHECK(session.unbind_motor(second));
    d->gate().arm("ota_write_begin");
    CHECK(session.start_ota(image, false, true));
    CHECK(d->gate().wait_until_hit("ota_write_begin", 2s));
    auto start = std::chrono::steady_clock::now();
    session.request_shutdown();
    CHECK(std::chrono::steady_clock::now() - start < 500ms && snap().shutdown_complete && !snap().connected);
}
TEST_END
