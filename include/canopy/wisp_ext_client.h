#pragma once
#include "canopy/detail/wisp_control_io.h"
#include <wisp_ext.h>
#include <wirelink/cpp/usb_ctrl.hpp>
#include <span>
#include <stdexcept>

namespace astrial::usb {
class ControlDevice;
}

namespace canopy {
struct WispError : std::runtime_error {
    explicit WispError(int status);
    int status;
};
class WispExtClient {
public:
    explicit WispExtClient(std::shared_ptr<IUsbDeviceHandle>, int interface_number = 1);
    WispExtClient(uint16_t vid, uint16_t pid, const std::string& serial, int interface_number = 1);
    ~WispExtClient();
    WispExtClient(const WispExtClient&) = delete;
    WispExtClient& operator=(const WispExtClient&) = delete;
    bool is_open() const { return session_.is_open(); }
    void close() { session_.close(); }
    capabilities_t get_capabilities();
    device_info_t get_device_info();
    link_diag_t get_link_diag(uint8_t channel = 0);
    std::vector<uint8_t> echo(std::span<const uint8_t>);
    void device_control(const device_control_request_t&);
    void sched_set(const sched_set_request_t&);
    sched_slot_status_t sched_get(uint8_t slot);
    void sched_ctrl(sched_action_t action, uint8_t mask);
    ota_info_response_t ota_info();
    void ota_begin(uint32_t bytes, uint32_t crc, uint32_t flags = 0);
    void ota_write(uint32_t seq, std::span<const uint8_t>);
    void ota_finish(bool permanent = false);
    void ota_abort();
    void ota_confirm();
    void reboot(uint8_t mode = 0);

private:
    // Session callbacks borrow the active I/O state until session teardown.
    detail::WispControlIo<std::shared_ptr<IUsbDeviceHandle>> handle_;
    detail::WispControlIo<std::unique_ptr<astrial::usb::ControlDevice>> control_;
    wirelink::Session session_;
};
} // namespace canopy
