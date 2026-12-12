#include "canopy/version.h"
#include "canopy/wisp_device_hooks.h"

#include <wirelink/usb_ctrl.h>
extern "C" {
#include "ctrl_device.h"
}

#include <nlohmann/json.hpp>
#include <array>
#include <barrier>
#include <fstream>
#include <functional>
#include <future>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>

namespace {

#define CHECK(expr) do { if (!(expr)) throw std::runtime_error(#expr); } while (false)

void check_codec() {
    capabilities_t caps{};
    caps.caps_flags = WISP_CAP_CAN_FD | WISP_CAP_FW_OTA;
    caps.max_sched_slots = 8;
    caps.timestamp_hz = 1'000'000;
    caps.max_ota_chunk_bytes = 192;
    std::array<uint8_t, CAPABILITIES_MAX_ENCODED_SIZE> bytes{};
    size_t length{};
    CHECK(capabilities_encode(&caps, bytes.data(), bytes.size(), &length) == WL_CODEC_OK);
    CHECK(length == capabilities_encoded_size(&caps));
    capabilities_t decoded{};
    CHECK(capabilities_decode(bytes.data(), length, &decoded) == WL_CODEC_OK);
    CHECK(decoded.caps_flags == caps.caps_flags);
    CHECK(decoded.max_sched_slots == 8 && decoded.max_ota_chunk_bytes == 192);
    CHECK(decoded.timestamp_hz == 1'000'000);
}

// Only the USB bus is simulated. Both ends run the real EP0 state machines.
struct DeviceTransport : wl_transport_t {
    wl_ctrl_device_t ctrl{};

    DeviceTransport() {
        static const auto callbacks = [] {
            wl_transport_ops_t table{};
            table.attach = [](wl_transport_t* t, const wl_transport_attach_t* info) -> wl_err_t {
                auto& d = static_cast<DeviceTransport*>(t)->ctrl;
                if (info->rx_wire_max > d.mtu || info->tx_wire_max > d.mtu)
                    return WL_ERR_FRAME_TOO_LONG;
                d.port = info->port;
                wl_ctrl_bus(&d, true, false);
                return WL_OK;
            };
            table.submit = [](wl_transport_t* t, const uint8_t* data, size_t n, wl_packet_token_t token) {
                return wl_ctrl_submit(&static_cast<DeviceTransport*>(t)->ctrl, data, n, token);
            };
            table.service = [](wl_transport_t* t, uint32_t) -> wl_err_t {
                wl_ctrl_service(&static_cast<DeviceTransport*>(t)->ctrl, true);
                return WL_OK;
            };
            table.take_link_loss = [](wl_transport_t* t) {
                return wl_ctrl_take_loss(&static_cast<DeviceTransport*>(t)->ctrl);
            };
            return table;
        }();
        ops = &callbacks;
        ctrl.mtu = 256;
    }

    static int transfer(void* user, uint8_t type, uint8_t op, uint16_t value, uint16_t index,
                        uint8_t* data, uint16_t length, uint32_t) {
        auto* d = static_cast<wl_ctrl_device_t*>(user);
        const wl_ctrl_request_t request{type, op, value, index, length};
        constexpr auto iface = canopy::wisp_ctrl_interface;
        if (type == WL_CTRL_IN)
            return wl_ctrl_in(d, iface, request, data, length);
        if (wl_ctrl_out(d, iface, request, nullptr, 0) ||
            (length && wl_ctrl_out(d, iface, request, data, length)))
            return WL_USB_CTRL_STALL;
        return length;
    }
};

struct Handler final : canopy::IWispDeviceHandler {
    uint8_t major{};
    uint32_t closed_peer{};

    wisp_status_t get_capabilities(const get_capabilities_request_t&, capabilities_t& out) noexcept override {
        out.fw_major = major;
        return WL_OK;
    }

    void on_session_close(uint32_t peer, wl_session_close_reason_t reason) noexcept override {
        if (reason == WL_SESSION_CLOSE_PEER) closed_peer = peer;
    }
};

void check_ep0(uint8_t id, std::barrier<>& ready) {
    DeviceTransport transport;
    wisp_device_node_t device{};
    CHECK(wisp_device_bind(&device, &transport) == WL_OK);
    Handler handler;
    handler.major = id;
    reboot_request_t reboot{};
    reboot_response_t ack{};
    CHECK(wisp_device_on_reboot(&device, &reboot, &ack) == WISP_BAD_STATE);
    canopy::WispDeviceHooks hooks(device, handler);
    ready.arrive_and_wait(); // Both routes must be live before either request.
    CHECK(wisp_device_on_reboot(&device, &reboot, &ack) == WISP_NOT_SUPPORTED);

    const wl_usb_ctrl_io_t io{&transport.ctrl, DeviceTransport::transfer, nullptr};
    wl_usb_ctrl_config_t config{};
    config.interface_number = canopy::wisp_ctrl_interface;
    config.io = &io;
    wl_usb_ctrl_t* raw{};
    CHECK(wl_usb_ctrl_open(&raw, &config) == WL_OK);
    std::unique_ptr<wl_usb_ctrl_t, decltype(&wl_usb_ctrl_close)> adapter(raw, wl_usb_ctrl_close);
    wisp_host_node_t host{};
    CHECK(wisp_host_bind_instance(&host, id, wl_usb_ctrl_transport(adapter.get())) == WL_OK);

    uint32_t now = 0;
    auto pump_until = [&](auto done) {
        while (!done()) {
            CHECK(now < 200);
            CHECK(wl_node_step(&device.node, now) == WL_OK);
            CHECK(wl_node_step(&host.node, now) == WL_OK);
            ++now;
        }
    };
    pump_until([&] { return wl_node_session_state(&host.node) == WL_SESSION_ACTIVE; });
    get_capabilities_request_t request{};
    uint8_t reply{};
    auto receive = [](void* user, wl_rpc_result_t result, const capabilities_t* caps) {
        if (result.outcome == WL_RPC_SUCCESS && caps)
            *static_cast<uint8_t*>(user) = caps->fw_major;
    };
    CHECK(wisp_host_call_get_capabilities_ex(&host, &request, now, 100, receive, &reply, nullptr) == WL_OK);
    pump_until([&] { return reply != 0; });
    CHECK(reply == id);
    CHECK(wl_node_session_close(&host.node) == WL_OK);
    pump_until([&] { return handler.closed_peer && wl_node_session_state(&host.node) == WL_SESSION_IDLE; });
    CHECK(handler.closed_peer == id);
    CHECK(wl_node_close(&host.node, now) == WL_OK);
    CHECK(wl_node_close(&device.node, now) == WL_OK);
}

void check_profile(const char* path) {
    std::ifstream file(path);
    CHECK(file.good());
    const auto profile = nlohmann::json::parse(file);
    CHECK(profile.at("model") == "DM4310" && profile.at("protocol") == "damiao_mit");
    const auto& ranges = profile.at("ranges");
    const auto& soft = profile.at("soft_limits");
    for (const std::string name : {"p", "v", "t", "kp", "kd"}) {
        auto low = soft.at(name + "_min").get<double>();
        auto high = soft.at(name + "_max").get<double>();
        CHECK(low < high && low >= ranges.at(name + "_min") && high <= ranges.at(name + "_max"));
    }
    CHECK(ranges.at("p_min") == -12.5 && ranges.at("p_max") == 12.5);
    CHECK(ranges.at("v_min") == -30 && ranges.at("v_max") == 30);
    CHECK(ranges.at("t_min") == -10 && ranges.at("t_max") == 10);
    CHECK(ranges.at("kp_min") == 0 && ranges.at("kp_max") == 500);
    CHECK(ranges.at("kd_min") == 0 && ranges.at("kd_max") == 5);
    int opcode = 252;
    for (auto key : {"enable", "disable", "set_zero"}) {
        auto command = nlohmann::json::array({255, 255, 255, 255, 255, 255, 255, opcode++});
        CHECK(profile.at("commands").at(key) == command);
    }
    const auto& fields = profile.at("feedback").at("fields");
    CHECK(fields.at("position").at("bits") == 16 && fields.at("torque").at("offset") == 36);
}

} // namespace

int main(int argc, char** argv) try {
    CHECK(argc == 2);
    CHECK(canopy::version == "0.1.0");
    CHECK(canopy::wirelink_version().starts_with("1."));
    CHECK(canopy::wisp_usb_vid == 0x2fe3 && canopy::wisp_usb_pid == 0x0002);
    CHECK(canopy::gs_usb_interface == 0 && canopy::wisp_ctrl_interface == 1);
    check_codec();
    check_profile(argv[1]);
    std::barrier ready(2);
    auto first = std::async(std::launch::async, check_ep0, 11, std::ref(ready));
    auto second = std::async(std::launch::async, check_ep0, 22, std::ref(ready));
    first.get();
    second.get();
    return 0;
} catch (const std::exception& error) {
    std::cerr << "Smoke check failed: " << error.what() << '\n';
    return 1;
}
