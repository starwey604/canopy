#include "check.h"
#include "canopy/virtual_wisp_usb.h"
#include "canopy/gs_usb.h"
#include "canopy/ota_image.h"
#include "canopy/wisp_ext_client.h"
using namespace canopy;
template <class F> void rejects(int code, F f) {
    try {
        f();
    } catch (const WispError& e) {
        CHECK(e.status == code);
        return;
    }
    throw std::runtime_error("RPC should have failed");
}
// Silence EP0 without closing USB or delivering the client's CLOSE.
struct SilentHost : IUsbDeviceHandle {
    std::shared_ptr<IUsbDeviceHandle> h;
    std::atomic_bool silent{};
    int control_transfer(uint8_t t, uint8_t o, uint16_t v, uint16_t i, uint8_t* p, uint16_t n,
                         uint32_t ms) override {
        return silent ? int(Disconnected) : h->control_transfer(t, o, v, i, p, n, ms);
    }
    int bulk_in(uint8_t, uint8_t*, int, uint32_t) override { return Stall; }
    int bulk_out(uint8_t, const uint8_t*, int, uint32_t) override { return Stall; }
    bool is_open() const override { return !silent; }
    void cancel_io() override {}
    void close() override {}
};
static void test_control_io_errors() {
    SilentHost host;
    detail::WispControlIo<SilentHost*> io{&host};
    for (int success : {0, 192}) {
        for (int i = 0; i < 3; ++i)
            CHECK(io.transfer_result(IoError) == WL_USB_CTRL_TIMEOUT);
        CHECK(io.transfer_result(IoError) == WL_USB_CTRL_IO_ERROR);
        CHECK(io.transfer_result(success) == success);
    }
    CHECK(io.transfer_result(IoError) == WL_USB_CTRL_TIMEOUT);
    CHECK(io.transfer_result(Disconnected) == WL_USB_CTRL_DISCONNECTED);
    CHECK(io.transfer_result(Cancelled) == WL_USB_CTRL_DISCONNECTED);
    CHECK(io.transfer_result(Stall) == WL_USB_CTRL_STALL);
    host.silent = true;
    CHECK(io.transfer_result(IoError) == WL_USB_CTRL_IO_ERROR);
}

int main() try {
    test_control_io_errors();
    VirtualWispUsbDevice device(VirtualProfile::WispCanFd, 0);
    auto h = device.open();
    GsUsbClient gs(h);
    auto bridge = std::make_shared<SilentHost>();
    bridge->h = h;
    sched_set_request_t cfg{0, 0, WISP_SLOT_ENABLED, 1, 1000, 0x321, {1, {42}}, false, 0};
    {
        WispExtClient w(bridge);
        auto c = w.get_capabilities();
        CHECK(c.caps_flags == (575 | WISP_CAP_ALIAS_STORE) && c.timestamp_hz == 1000000 &&
              c.flash_slot_bytes == 90112 && c.max_sched_slots == 8 && c.max_ota_chunk_bytes == 192);
        CHECK(w.get_device_info().uid.length == 12 && !w.get_link_diag().iso_en_active);
        device_control_request_t control{};
        control.has_identify_ms = true;
        control.identify_ms = 3000;
        CHECK(device_control_request_set_set_alias(&control, "Bench A"));
        w.device_control(control);
        CHECK(device.identifying());
        control.identify_ms = 0;
        auto info = w.get_device_info();
        CHECK(info.has_alias && std::string(info.alias.data) == "Bench A");
        CHECK(device_control_request_set_set_alias(&control, ""));
        w.device_control(control);
        CHECK(!w.get_device_info().has_alias && !device.identifying());
        std::vector<uint8_t> bytes(64, 42);
        CHECK(w.echo(bytes) == bytes);
        rejects(WISP_BAD_PARAM, [&] { w.get_link_diag(1); });
        auto bad = cfg;
        bad.flags |= WISP_SLOT_BRS;
        rejects(WISP_BAD_PARAM, [&] { w.sched_set(bad); });
        bad = cfg;
        bad.slot = 8;
        rejects(WISP_BAD_PARAM, [&] { w.sched_set(bad); });
        bad = cfg;
        bad.period_us = 499;
        rejects(WISP_BAD_PARAM, [&] { w.sched_set(bad); });
        w.sched_set(cfg);
        rejects(WISP_NET_DOWN, [&] { w.sched_ctrl(WISP_SCHED_START, 1); });
        gs.start();
        CHECK(w.get_link_diag().iso_en_active);
        rejects(WISP_CAN_ACTIVE, [&] { w.ota_begin(100, 0); });
        w.sched_ctrl(WISP_SCHED_START, 1);
        eventually([&] { return device.bus_tx_count() > 3; });
        CanFrame f;
        CHECK(gs.receive(f, 15) == Timeout);
        CHECK(w.sched_get(0).tx_ok >= 4 && w.get_link_diag().sched_active_mask == 1);
        device.inject_bus_off(true);
        eventually([&] { return w.sched_get(0).tx_err > 0; });
        CHECK(w.get_link_diag().sched_tx_err > 0);
        device.inject_bus_off(false);
        w.sched_set(cfg);
        CHECK(!w.get_link_diag().sched_active_mask && !w.sched_get(0).tx_ok);
        w.sched_ctrl(WISP_SCHED_START, 1);
        w.sched_ctrl(WISP_SCHED_STOP, 1);
        CHECK(!w.get_link_diag().sched_active_mask);
        w.sched_ctrl(WISP_SCHED_CLEAR, 1);
        CHECK(!w.sched_get(0).cfg.period_us);
        w.sched_set(cfg);
        w.sched_ctrl(WISP_SCHED_START, 1);
        gs.stop();
        auto diag = w.get_link_diag();
        CHECK(!diag.iso_en_active && !diag.sched_active_mask);
        gs.start();
        CHECK(!w.get_link_diag().sched_active_mask);
        w.sched_ctrl(WISP_SCHED_START, 1);
        bridge->silent = true;
    }
    auto count = device.bus_tx_count();
    std::this_thread::sleep_for(2200ms);
    CHECK(device.bus_tx_count() > count);
    count = device.bus_tx_count();
    std::this_thread::sleep_for(30ms);
    CHECK(device.bus_tx_count() == count);
    {
        WispExtClient w(h);
        CHECK(w.get_link_diag().channel_started && !w.get_link_diag().sched_active_mask);
        w.sched_ctrl(WISP_SCHED_START, 1);
        device.simulate_usb_disconnect();
        CHECK(!h->is_open() && !device.present());
        count = device.bus_tx_count();
        std::this_thread::sleep_for(20ms);
        CHECK(device.bus_tx_count() == count);
    }
    device.simulate_usb_reconnect();
    h = device.open();
    auto reboot = [&](WispExtClient& w) {
        w.reboot();
        eventually([&] { return !h->is_open(); });
        CHECK(!device.present());
        eventually([&] { return device.present(); });
        h = device.open();
        CHECK(h);
    };
    auto upload = [](WispExtClient& w, uint8_t v) {
        auto bytes = build_synthetic_mcuboot_image(v, 2, 3, 456, 500);
        w.ota_begin(bytes.size(), crc32_ieee(bytes));
        for (size_t i = 0; i < bytes.size(); i += 192)
            w.ota_write(i / 192, std::span(bytes).subspan(i, std::min<size_t>(192, bytes.size() - i)));
        w.ota_finish();
        CHECK(w.ota_info().state == WISP_OTA_READY);
    };
    {
        WispExtClient w(h);
        CHECK(!w.get_link_diag().sched_active_mask);
        rejects(WISP_BAD_PARAM, [&] { w.ota_begin(90113, 1); });
        auto bytes = build_synthetic_mcuboot_image(1, 2, 3, 4, 100);
        w.ota_begin(100, 0);
        std::vector<uint8_t> big(193);
        rejects(WISP_BAD_PARAM, [&] { w.ota_write(0, big); });
        rejects(WISP_BUSY, [&] { w.sched_ctrl(WISP_SCHED_START, 1); });
        rejects(WISP_BAD_SEQ, [&] { w.ota_write(1, bytes); });
        bytes[0] ^= 1;
        rejects(WISP_BAD_HEADER, [&] { w.ota_write(0, bytes); });
        bytes[0] ^= 1;
        w.ota_write(0, bytes);
        rejects(WISP_CRC_MISMATCH, [&] { w.ota_finish(); });
        CHECK(w.ota_info().state == WISP_OTA_ERROR);
        w.ota_abort();
        CHECK(w.ota_info().state == WISP_OTA_IDLE);
        upload(w, 2);
        reboot(w);
    }
    {
        WispExtClient w(h);
        CHECK(w.get_capabilities().fw_major == 2 && !w.get_device_info().img_confirmed &&
              w.ota_info().slot0_ver.build_num == 456);
        rejects(WISP_BAD_STATE, [&] { w.ota_begin(128, 0); });
        w.ota_confirm();
        CHECK(w.ota_info().img_confirmed);
        upload(w, 3);
        reboot(w);
    }
    {
        WispExtClient w(h);
        CHECK(w.get_capabilities().fw_major == 3 && !w.ota_info().img_confirmed);
        reboot(w);
    }
    WispExtClient w(h);
    CHECK(w.get_capabilities().fw_major == 2 && w.ota_info().img_confirmed &&
          w.get_device_info().reset_count == 3);
}
TEST_END
