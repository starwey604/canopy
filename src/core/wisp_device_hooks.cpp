#include "canopy/wisp_device_hooks.h"

#include <stdexcept>

namespace canopy {

WispDeviceHooks::WispDeviceHooks(wisp_device_node_t& device, IWispDeviceHandler& handler)
    : node_(device.node) {
    // WLC initializes the static server's owner context to null on bind.
    if (node_.user) {
        throw std::logic_error("Wisp device already has a handler");
    }
    node_.user = &handler;
}

WispDeviceHooks::~WispDeviceHooks() {
    node_.user = nullptr;
}

} // namespace canopy

static canopy::IWispDeviceHandler* handler(wisp_device_node_t* self) noexcept {
    return static_cast<canopy::IWispDeviceHandler*>(self->node.user);
}

extern "C" void wisp_session_open(wisp_device_node_t* self, uint32_t peer) {
    if (auto* target = handler(self))
        target->on_session_open(peer);
}

extern "C" void wisp_device_on_session_close(wisp_device_node_t* self, uint32_t peer,
                                             wl_session_close_reason_t reason) {
    if (auto* target = handler(self)) {
        target->on_session_close(peer, reason);
    }
}

#define CANOPY_RPC(name, request, response)                                                                \
    extern "C" int32_t wisp_device_on_##name(wisp_device_node_t* self, const request* in, response* out) { \
        auto* target = handler(self);                                                                      \
        return target ? target->name(*in, *out) : WISP_BAD_STATE;                                          \
    }

CANOPY_RPC(get_capabilities, get_capabilities_request_t, capabilities_t)
CANOPY_RPC(get_device_info, get_device_info_request_t, device_info_t)
CANOPY_RPC(get_link_diag, link_diag_request_t, link_diag_t)
CANOPY_RPC(echo, echo_request_t, echo_payload_t)
CANOPY_RPC(sched_set, sched_set_request_t, sched_set_response_t)
CANOPY_RPC(sched_get, sched_slot_request_t, sched_slot_status_t)
CANOPY_RPC(sched_ctrl, sched_ctrl_request_t, sched_ctrl_response_t)
CANOPY_RPC(ota_info, ota_info_request_t, ota_info_response_t)
CANOPY_RPC(ota_begin, ota_begin_request_t, ota_begin_response_t)
CANOPY_RPC(ota_write, ota_write_request_t, ota_write_response_t)
CANOPY_RPC(ota_finish, ota_finish_request_t, ota_finish_response_t)
CANOPY_RPC(ota_abort, ota_abort_request_t, ota_abort_response_t)
CANOPY_RPC(ota_confirm, ota_confirm_request_t, ota_confirm_response_t)
CANOPY_RPC(reboot, reboot_request_t, reboot_response_t)

CANOPY_RPC(can_set_timing, can_set_timing_request_t, can_set_timing_response_t)
CANOPY_RPC(can_set_mode, can_set_mode_request_t, can_set_mode_response_t)
CANOPY_RPC(can_control, can_control_request_t, can_control_response_t)
CANOPY_RPC(stream_set_config, stream_set_config_request_t, stream_set_config_response_t)
CANOPY_RPC(filter_set, filter_set_request_t, filter_set_response_t)
CANOPY_RPC(filter_get, filter_get_request_t, filter_get_response_t)
CANOPY_RPC(get_clock_sync, get_clock_sync_request_t, clock_sync_response_t)
CANOPY_RPC(device_control, device_control_request_t, device_control_response_t)
#undef CANOPY_RPC
