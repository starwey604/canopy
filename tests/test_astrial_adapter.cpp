#include "check.h"
#include "astrial_usb.h"
#include "ota_reconnect.h"
#include "usb_read_queue.h"
#include <future>
#include <tl/expected.hpp>

using namespace canopy;
using namespace astrial::usb;

namespace {
void descriptors() {
    DeviceInfo info{};
    info.vendor_id = 0x2fe3;
    info.product_id = 2;
    info.serial_number = "WISP01";
    info.bus_number = 3;
    info.port_path = {2, 5};
    info.interfaces = {
        {0, 0, 0xff, 0, 0, {{0x83, EndpointDirection::In, TransferType::Interrupt},
                            {0x81, EndpointDirection::In}, {0x01}, {0x02}, {0x03}}},
        {1, 0, 0xff, 0x57, 0x43, {}}};
    auto d = parse_astrial_adapter(info);
    CHECK(d && d->has_wisp_ext && d->wisp_ext_interface == 1 && d->supports_fd);
    CHECK(d->in_endpoint == 0x81 && d->out_endpoint == 2);
    CHECK(d->id == "usb://12259:2/3.2.5/WISP01" && d->display_name == "WispCAN FD WISP01");

    info.product_id = 3;
    CHECK(!parse_astrial_adapter(info)); // only the SDK owns native bulk
    info.product_id = 2;
    DeviceInfo pair[]{info, info};
    ++pair[1].bus_number;
    CHECK(!unique_usb_selector(pair, info));
    pair[1].port_path = {4};
    CHECK(unique_usb_selector(pair, info));

    info.interfaces[1].interface_protocol = 0;
    CHECK(!parse_astrial_adapter(info)->has_wisp_ext);
    info.interfaces.resize(1);
    info.vendor_id = 0x1d50;
    info.product_id = 0x606f;
    info.serial_number.clear();
    info.interfaces[0].endpoints = {{0x85, EndpointDirection::In}, {0x04}};
    d = parse_astrial_adapter(info);
    CHECK(d && !d->has_wisp_ext && !d->wisp_ext_interface && d->display_name == "gs_usb");
    CHECK(d->in_endpoint == 0x85 && d->out_endpoint == 4 && d->id == "usb://7504:24687/3.2.5");
    info.vendor_id = 0x1209;
    CHECK(!parse_astrial_adapter(info));
    info.product_id = 0x2323;
    CHECK(parse_astrial_adapter(info));
    info.product_id = 0xca01;
    CHECK(parse_astrial_adapter(info));
    info.interfaces[0].alternate_setting = 1;
    CHECK(!parse_astrial_adapter(info));
    info.interfaces[0].alternate_setting = 0;
    info.interfaces[0].endpoints.pop_back();
    info.interfaces.push_back({1, 0, 0xff, 0x57, 0x43, {{0x02}}});
    CHECK(!parse_astrial_adapter(info));
}

void reconnect_paths() {
    AdapterDescriptor gs{"usb:2", "", BackendKind::UsbGsUsb, 0x2fe3, 2, "unit", true};
    AdapterDescriptor native{"usb:3", "", BackendKind::UsbWispNative, 0x2fe3, 3, "unit", true};
    auto other = native;
    other.serial = "neighbor";
    auto socket = gs;
    socket.kind = BackendKind::SocketCan;
    socket.id = "socketcan://can0";
    auto list = ota_candidates(gs, {other, native});
    CHECK(list.size() == 1 && list[0].id == native.id);
    list = ota_candidates(native, {socket, gs});
    CHECK(list.size() == 2 && list[0].id == gs.id && list[1].id == socket.id);
    CHECK(ota_candidates(socket, {gs, socket}).front().id == socket.id);
    native.serial.clear();
    CHECK(ota_candidates(native, {gs, socket}).empty());
}
void packets() {
    UsbReadQueue queue;
    uint8_t data[]{1, 2, 3};
    CHECK(queue.read(data, 3, 1) == Timeout);
    queue.push(data);
    data[0] = 9;
    queue.push(data);
    data[2] = 0;
    CHECK(queue.read(data, 2, 10) == 3 && data[0] == 1 && data[2] == 0);
    CHECK(queue.read(data, 3, 10) == 3 && data[0] == 9);
    for (size_t i = 0; i < UsbReadQueue::capacity + 2; ++i)
        queue.push(data);
    CHECK(queue.take_drops() == 2 && queue.take_drops() == 0);
    queue.disconnect();
    CHECK(queue.read(data, 3, 10) == Disconnected);

    for (bool cancel : {true, false}) {
        UsbReadQueue pending;
        auto reader = std::async(std::launch::async, [&] { return pending.read(data, 3, 2000); });
        CHECK(reader.wait_for(5ms) == std::future_status::timeout);
        if (cancel)
            pending.cancel();
        else
            pending.disconnect();
        CHECK(reader.wait_for(500ms) == std::future_status::ready);
        CHECK(reader.get() == (cancel ? Cancelled : Disconnected));
    }
}

struct ControlProbe {
    template <class Byte>
    tl::expected<size_t, std::error_code> control_transfer(ControlSetup setup, std::span<Byte> data,
                                                          std::chrono::milliseconds timeout) {
        CHECK(timeout == 123ms && setup.request == 5 && setup.value == 9 && setup.index == 1);
        if constexpr (std::is_const_v<Byte>) {
            CHECK(setup.request_type == 0x41 && data[0] == 42);
        } else {
            CHECK(setup.request_type == 0xc1);
            data[0] = 42;
        }
        return data.size();
    }
};
} // namespace

int main() try {
    descriptors();
    reconnect_paths();
    packets();
    ControlProbe probe;
    uint8_t value{};
    CHECK(astrial_control(probe, {0xc1, 5, 9, 1}, &value, 1, 123) == 1 && value == 42);
    CHECK(astrial_control(probe, {0x41, 5, 9, 1}, &value, 1, 123) == 1);
    CHECK(usb_error(Error::TransferStalled) == Stall && usb_error(Error::TransferTimeout) == Timeout);
    CHECK(usb_error(Error::TransferCancelled) == Cancelled);
    CHECK(usb_error(Error::DeviceDisconnected) == Disconnected && usb_error(Error::IoError) == IoError);
}
TEST_END
