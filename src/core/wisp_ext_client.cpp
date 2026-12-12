#include "canopy/wisp_ext_client.h"

namespace canopy {
namespace {
const char* describe(int n) {
    constexpr const char* names[] = {"OK",
                                     "WISP_BAD_PARAM",
                                     "WISP_BAD_STATE",
                                     "WISP_BAD_SEQ",
                                     "WISP_BAD_HEADER",
                                     "WISP_CAN_ACTIVE",
                                     "WISP_FLASH_ERR",
                                     "WISP_CRC_MISMATCH",
                                     "WISP_BOOT_MARK_ERR",
                                     "WISP_BUSY",
                                     "WISP_NET_DOWN",
                                     "WISP_IO_ERR",
                                     "WISP_NOT_SUPPORTED",
                                     "WISP_ABORTED"};
    return n < 0 ? wl_err_str(n) : n <= WISP_ABORTED ? names[n] : "Unknown Wisp status";
}
wl_err_t create(uint32_t instance, wl_transport_t* t, wl_node_t** out) {
    auto host = new (std::nothrow) wisp_host_node_t{};
    if (!host)
        return WL_ERR_NO_MEM;
    auto err = wisp_host_bind_instance(host, instance, t);
    if (err == WL_OK)
        *out = &host->node;
    else
        delete host;
    return err;
}
void destroy(wl_node_t* node) noexcept { delete reinterpret_cast<wisp_host_node_t*>(node); }
wirelink::Session connect(wirelink::UsbCtrlOptions options) {
    options.connect_timeout_ms = 1500;
    options.transfer_timeout_ms = 1000;
    auto result = wirelink::connect_usb_ctrl(options, {create, destroy});
    if (!result)
        throw WispError(result.error().completion.status);
    return std::move(result).value();
}
wirelink::Session injected(IUsbDeviceHandle* h, int iface) {
    if (!h)
        throw WispError(WL_ERR_INVALID_ARG);
    wl_usb_ctrl_io_t io{h,
                        [](void* user, uint8_t type, uint8_t op, uint16_t val, uint16_t index, uint8_t* p,
                           uint16_t len, uint32_t timeout) noexcept -> int {
                            try {
                                int rc = static_cast<IUsbDeviceHandle*>(user)->control_transfer(
                                    type, op, val, index, p, len, timeout);
                                return rc == Cancelled ? int(WL_USB_CTRL_DISCONNECTED) : rc;
                            } catch (...) {
                                return WL_USB_CTRL_IO_ERROR;
                            }
                        },
                        nullptr};
    return connect({.interface_number = iface, .io = &io});
}
// The Session owns admitted work, including the response buffer through terminal completion.
template <class Req, class Res>
Res rpc(wirelink::Session& session,
        wl_err_t (*fn)(wisp_host_node_t*, const Req*, uint32_t, uint32_t,
                       void (*)(void*, wl_rpc_result_t, const Res*), void*, wl_call_handle_t*),
        const std::type_identity_t<Req>& req = {}) {
    struct Call final : wirelink::detail::OperationState<Res> {
        decltype(fn) invoke;
        Req request;
        Res response{};
        wl_host_rpc_notify_fn notify{};
        void* context{};
        Res decode_response() override { return response; }
        wl_err_t submit(uint32_t now, uint32_t timeout, wl_host_rpc_notify_fn cb, void* user,
                        wl_call_handle_t* handle) noexcept override {
            notify = cb;
            context = user;
            return invoke(
                reinterpret_cast<wisp_host_node_t*>(this->endpoint), &request, now, timeout,
                [](void* ctx, wl_rpc_result_t r, const Res* data) {
                    auto& call = *static_cast<Call*>(ctx);
                    if (data)
                        call.response = *data;
                    call.notify(call.context, r);
                },
                this, handle);
        }
    };
    auto task = std::make_shared<Call>();
    task->invoke = fn;
    task->request = req;
    auto rc = session.submit(task, 3000);
    if (rc != WL_OK)
        throw WispError(rc);
    auto r = task->result();
    if (!r)
        throw WispError(r.error().completion.status);
    return r.value();
}
} // namespace
WispError::WispError(int n)
    : std::runtime_error(std::string(describe(n)) + " (" + std::to_string(n) + ")"), status(n) {}
WispExtClient::WispExtClient(std::shared_ptr<IUsbDeviceHandle> h, int iface)
    : handle_(std::move(h)), session_(injected(handle_.get(), iface)) {}
WispExtClient::WispExtClient(uint16_t vid, uint16_t pid, const std::string& serial, int iface)
    : session_(connect({.vid = vid, .pid = pid, .serial_number = serial, .interface_number = iface})) {}
capabilities_t WispExtClient::get_capabilities() { return rpc(session_, wisp_host_call_get_capabilities_ex); }
device_info_t WispExtClient::get_device_info() { return rpc(session_, wisp_host_call_get_device_info_ex); }
link_diag_t WispExtClient::get_link_diag(uint8_t channel) {
    return rpc(session_, wisp_host_call_get_link_diag_ex, {channel});
}
std::vector<uint8_t> WispExtClient::echo(std::span<const uint8_t> bytes) {
    echo_request_t req{};
    if (!echo_request_set_data(&req, bytes.data(), bytes.size()))
        throw WispError(WISP_BAD_PARAM);
    auto r = rpc(session_, wisp_host_call_echo_ex, req);
    return {r.data.data, r.data.data + r.data.length};
}
void WispExtClient::sched_set(const sched_set_request_t& req) {
    rpc(session_, wisp_host_call_sched_set_ex, req);
}
sched_slot_status_t WispExtClient::sched_get(uint8_t slot) {
    return rpc(session_, wisp_host_call_sched_get_ex, {slot});
}
void WispExtClient::sched_ctrl(sched_action_t action, uint8_t mask) {
    rpc(session_, wisp_host_call_sched_ctrl_ex, {action, mask});
}
ota_info_response_t WispExtClient::ota_info() { return rpc(session_, wisp_host_call_ota_info_ex); }
void WispExtClient::ota_begin(uint32_t bytes, uint32_t crc, uint32_t flags) {
    rpc(session_, wisp_host_call_ota_begin_ex, {bytes, crc, flags});
}
void WispExtClient::ota_write(uint32_t seq, std::span<const uint8_t> bytes) {
    ota_write_request_t req{};
    req.seq = seq;
    if (!ota_write_request_set_data(&req, bytes.data(), bytes.size()))
        throw WispError(WISP_BAD_PARAM);
    rpc(session_, wisp_host_call_ota_write_ex, req);
}
void WispExtClient::ota_finish(bool permanent) { rpc(session_, wisp_host_call_ota_finish_ex, {permanent}); }
void WispExtClient::ota_abort() { rpc(session_, wisp_host_call_ota_abort_ex); }
void WispExtClient::ota_confirm() { rpc(session_, wisp_host_call_ota_confirm_ex); }
void WispExtClient::reboot(uint8_t mode) { rpc(session_, wisp_host_call_reboot_ex, {mode}); }
} // namespace canopy
