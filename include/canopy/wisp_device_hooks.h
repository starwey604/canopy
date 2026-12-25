#pragma once

#include <wisp_ext.h>

namespace canopy {

// Called synchronously by the node owner. Never unwind across the C ABI.
class IWispDeviceHandler {
public:
    virtual ~IWispDeviceHandler() = default;
    virtual void on_session_open(uint32_t) noexcept {}
    virtual void on_session_close(uint32_t, wl_session_close_reason_t) noexcept {}

    virtual wisp_status_t get_capabilities(const get_capabilities_request_t&, capabilities_t&) noexcept {
        return WISP_NOT_SUPPORTED;
    }
    virtual wisp_status_t get_device_info(const get_device_info_request_t&, device_info_t&) noexcept {
        return WISP_NOT_SUPPORTED;
    }
    virtual wisp_status_t get_link_diag(const link_diag_request_t&, link_diag_t&) noexcept {
        return WISP_NOT_SUPPORTED;
    }
    virtual wisp_status_t echo(const echo_request_t&, echo_payload_t&) noexcept {
        return WISP_NOT_SUPPORTED;
    }
    virtual wisp_status_t sched_set(const sched_set_request_t&, sched_set_response_t&) noexcept {
        return WISP_NOT_SUPPORTED;
    }
    virtual wisp_status_t sched_get(const sched_slot_request_t&, sched_slot_status_t&) noexcept {
        return WISP_NOT_SUPPORTED;
    }
    virtual wisp_status_t sched_ctrl(const sched_ctrl_request_t&, sched_ctrl_response_t&) noexcept {
        return WISP_NOT_SUPPORTED;
    }
    virtual wisp_status_t ota_info(const ota_info_request_t&, ota_info_response_t&) noexcept {
        return WISP_NOT_SUPPORTED;
    }
    virtual wisp_status_t ota_begin(const ota_begin_request_t&, ota_begin_response_t&) noexcept {
        return WISP_NOT_SUPPORTED;
    }
    virtual wisp_status_t ota_write(const ota_write_request_t&, ota_write_response_t&) noexcept {
        return WISP_NOT_SUPPORTED;
    }
    virtual wisp_status_t ota_finish(const ota_finish_request_t&, ota_finish_response_t&) noexcept {
        return WISP_NOT_SUPPORTED;
    }
    virtual wisp_status_t ota_abort(const ota_abort_request_t&, ota_abort_response_t&) noexcept {
        return WISP_NOT_SUPPORTED;
    }
    virtual wisp_status_t ota_confirm(const ota_confirm_request_t&, ota_confirm_response_t&) noexcept {
        return WISP_NOT_SUPPORTED;
    }
    virtual wisp_status_t can_set_timing(const can_set_timing_request_t&,
                                         can_set_timing_response_t&) noexcept {
        return WISP_NOT_SUPPORTED;
    }
    virtual wisp_status_t can_set_mode(const can_set_mode_request_t&, can_set_mode_response_t&) noexcept {
        return WISP_NOT_SUPPORTED;
    }
    virtual wisp_status_t can_control(const can_control_request_t&, can_control_response_t&) noexcept {
        return WISP_NOT_SUPPORTED;
    }
    virtual wisp_status_t stream_set_config(const stream_set_config_request_t&,
                                            stream_set_config_response_t&) noexcept {
        return WISP_NOT_SUPPORTED;
    }
    virtual wisp_status_t filter_set(const filter_set_request_t&, filter_set_response_t&) noexcept {
        return WISP_NOT_SUPPORTED;
    }
    virtual wisp_status_t filter_get(const filter_get_request_t&, filter_get_response_t&) noexcept {
        return WISP_NOT_SUPPORTED;
    }
    virtual wisp_status_t get_clock_sync(const get_clock_sync_request_t&, clock_sync_response_t&) noexcept {
        return WISP_NOT_SUPPORTED;
    }
    virtual wisp_status_t device_control(const device_control_request_t&,
                                         device_control_response_t&) noexcept {
        return WISP_NOT_SUPPORTED;
    }
    virtual wisp_status_t reboot(const reboot_request_t&, reboot_response_t&) noexcept {
        return WISP_NOT_SUPPORTED;
    }
};

// Construct after wisp_device_bind*, before stepping. Keep the node and handler
// alive through close; attach/detach on the same serialized owner as wl_node_step.
// Separate nodes share no routing state and may run on different threads.
class WispDeviceHooks final {
public:
    WispDeviceHooks(wisp_device_node_t& device, IWispDeviceHandler& handler);
    ~WispDeviceHooks();
    WispDeviceHooks(const WispDeviceHooks&) = delete;
    WispDeviceHooks& operator=(const WispDeviceHooks&) = delete;

private:
    wl_node_t& node_;
};

} // namespace canopy
