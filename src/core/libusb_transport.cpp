#include "canopy/usb_transport.h"
#include "canopy/version.h"
#include <libusb.h>
#include <algorithm>
#include <thread>
#include <condition_variable>
#include <mutex>
#include <set>

namespace canopy {
namespace {
using Context = std::shared_ptr<libusb_context>;
using Device = std::unique_ptr<libusb_device_handle, decltype(&libusb_close)>;
int translate(int rc) {
    switch (rc) {
    case LIBUSB_ERROR_PIPE:
        return Stall;
    case LIBUSB_ERROR_TIMEOUT:
        return Timeout;
    case LIBUSB_ERROR_NO_DEVICE:
        return Disconnected;
    case LIBUSB_ERROR_INTERRUPTED:
        return Cancelled;
    default:
        return rc < 0 ? int(IoError) : rc;
    }
}
struct Ports {
    uint8_t in{}, out{}, ctrl{};
};
class Handle final : public IUsbDeviceHandle {
    Context context;
    Device device;
    Ports ports;
    mutable std::mutex mutex;
    std::condition_variable cv;
    std::set<libusb_transfer*> pending;
    bool closing{}, gone{};
    unsigned controls{};
    std::jthread events;
    struct Completion {
        Handle* self;
        bool done{};
    };
    static void LIBUSB_CALL complete(libusb_transfer* t) {
        auto& c = *static_cast<Completion*>(t->user_data);
        std::lock_guard lock(c.self->mutex);
        c.done = true;
        c.self->cv.notify_all();
    }
    int bulk(uint8_t ep, uint8_t* data, int length, uint32_t ms) {
        std::unique_ptr<libusb_transfer, decltype(&libusb_free_transfer)> t(libusb_alloc_transfer(0),
                                                                            libusb_free_transfer);
        if (!t || length < 0 || !data)
            return IoError;
        std::unique_lock lock(mutex);
        if (closing || gone)
            return Disconnected;
        Completion c{this};
        libusb_fill_bulk_transfer(t.get(), device.get(), ep, data, length, complete, &c, ms);
        pending.insert(t.get());
        int rc = libusb_submit_transfer(t.get());
        if (!rc) {
            cv.wait(lock, [&] { return c.done; });
            switch (t->status) {
            case LIBUSB_TRANSFER_COMPLETED:
                rc = t->actual_length;
                break;
            case LIBUSB_TRANSFER_CANCELLED:
                rc = Cancelled;
                break;
            case LIBUSB_TRANSFER_NO_DEVICE:
                rc = Disconnected;
                break;
            case LIBUSB_TRANSFER_STALL:
                rc = Stall;
                break;
            case LIBUSB_TRANSFER_TIMED_OUT:
                rc = Timeout;
                break;
            default:
                rc = IoError;
            }
        } else
            rc = translate(rc);
        if (rc == Disconnected)
            gone = true;
        pending.erase(t.get());
        cv.notify_all();
        return rc;
    }

public:
    Handle(Context ctx, Device h, Ports p)
        : context(std::move(ctx)), device(std::move(h)), ports(p), events([this](std::stop_token stop) {
              while (!stop.stop_requested()) {
                  timeval timeout{0, 10000};
                  libusb_handle_events_timeout_completed(context.get(), &timeout, nullptr);
              }
          }) {}
    ~Handle() override { close(); }
    bool is_open() const override {
        std::lock_guard lock(mutex);
        return !closing && !gone;
    }
    void cancel_io() override {
        std::lock_guard lock(mutex);
        for (auto* t : pending)
            libusb_cancel_transfer(t);
    }
    void close() override {
        std::unique_lock lock(mutex);
        if (closing) {
            cv.wait(lock, [this] { return !device; });
            return;
        }
        closing = true;
        for (auto* t : pending)
            libusb_cancel_transfer(t);
        cv.wait(lock, [this] { return pending.empty() && !controls; });
        events.request_stop();
        libusb_interrupt_event_handler(context.get());
        events.join();
        if (ports.ctrl)
            libusb_release_interface(device.get(), ports.ctrl);
        libusb_release_interface(device.get(), 0);
        device.reset();
        cv.notify_all();
    }
    uint8_t in_endpoint() const override { return ports.in; }
    uint8_t out_endpoint() const override { return ports.out; }
    int bulk_out(uint8_t ep, const uint8_t* data, int n, uint32_t ms) override {
        return ep == ports.out ? bulk(ep, const_cast<uint8_t*>(data), n, ms) : int(Stall);
    }
    int bulk_in(uint8_t ep, uint8_t* data, int n, uint32_t ms) override {
        return ep == ports.in ? bulk(ep, data, n, ms) : int(Stall);
    }
    int control_transfer(uint8_t type, uint8_t op, uint16_t value, uint16_t index, uint8_t* p, uint16_t len,
                         uint32_t ms) override {
        std::unique_lock lock(mutex);
        if (closing || gone)
            return Disconnected;
        ++controls;
        lock.unlock();
        auto rc = translate(libusb_control_transfer(device.get(), type, op, value, index, p, len, ms));
        lock.lock();
        --controls;
        cv.notify_all();
        if (rc == Disconnected)
            gone = true;
        return rc;
    }
};
struct Devices {
    Context ctx;
    libusb_device** list{};
    Devices() {
        libusb_context* c{};
#if LIBUSB_API_VERSION >= 0x0100010A
        if (libusb_init_context(&c, nullptr, 0))
            return;
#else
        if (libusb_init(&c))
            return;
#endif
        ctx = Context(c, libusb_exit);
        if (libusb_get_device_list(c, &list) < 0)
            list = nullptr;
    }
    ~Devices() {
        if (list)
            libusb_free_device_list(list, 1);
    }
};
bool supported(uint16_t vid, uint16_t pid) {
    return (vid == wisp_usb_vid && pid == wisp_usb_pid) || (vid == 0x1d50 && pid == 0x606f) ||
           (vid == 0x1209 && (pid == 0x2323 || pid == 0xca01));
}
Ports endpoints(libusb_device* device) {
    libusb_config_descriptor* raw{};
    if (libusb_get_active_config_descriptor(device, &raw))
        return {};
    std::unique_ptr<libusb_config_descriptor, decltype(&libusb_free_config_descriptor)> config(
        raw, libusb_free_config_descriptor);
    Ports ports;
    for (int i = 0; i < raw->bNumInterfaces; ++i) {
        auto& iface = raw->interface[i];
        if (!iface.num_altsetting)
            continue;
        auto& a = iface.altsetting[0];
        if (a.bInterfaceClass == 0xff && a.bInterfaceSubClass == 0x57 && a.bInterfaceProtocol == 0x43)
            ports.ctrl = a.bInterfaceNumber;
        if (a.bInterfaceNumber != 0)
            continue;
        for (int j = 0; j < a.bNumEndpoints; ++j) {
            auto& e = a.endpoint[j];
            if ((e.bmAttributes & LIBUSB_TRANSFER_TYPE_MASK) != LIBUSB_TRANSFER_TYPE_BULK)
                continue;
            if (e.bEndpointAddress & 0x80)
                ports.in = e.bEndpointAddress;
            else if (!ports.out || e.bEndpointAddress == 2)
                ports.out = e.bEndpointAddress;
        }
    }
    return ports;
}
template <class Visit> void scan(Visit visit) {
    Devices devices;
    if (!devices.list)
        return;
    for (auto it = devices.list; *it; ++it) {
        auto dev = *it;
        libusb_device_descriptor desc{};
        if (libusb_get_device_descriptor(dev, &desc) || !supported(desc.idVendor, desc.idProduct))
            continue;
        auto ports = endpoints(dev);
        if (!ports.in || !ports.out)
            continue;
        libusb_device_handle* raw{};
        libusb_open(dev, &raw);
        Device h(raw, libusb_close);
        std::string serial;
        if (h && desc.iSerialNumber) {
            unsigned char s[256];
            int n = libusb_get_string_descriptor_ascii(raw, desc.iSerialNumber, s, sizeof s);
            if (n > 0)
                serial.assign(reinterpret_cast<char*>(s), n);
        }
        std::string id = "usb://" + std::to_string(desc.idVendor) + ":" + std::to_string(desc.idProduct) +
                         "/" + std::to_string(libusb_get_bus_number(dev));
        uint8_t path[8];
        int n = libusb_get_port_numbers(dev, path, sizeof path);
        for (int i = 0; i < n; ++i)
            id += "." + std::to_string(path[i]);
        if (n <= 0 && serial.empty())
            id += "/" + std::to_string(libusb_get_device_address(dev));
        if (!serial.empty())
            id += "/" + serial;
        AdapterDescriptor d{id,
                            (ports.ctrl ? "WispCAN FD " : "gs_usb ") + serial,
                            BackendKind::LibusbGsUsb,
                            desc.idVendor,
                            desc.idProduct,
                            serial,
                            bool(ports.ctrl),
                            bool(ports.ctrl),
                            ports.ctrl};
        if (visit(d, devices.ctx, h, ports))
            break;
    }
}
} // namespace
std::vector<AdapterDescriptor> LibusbTransport::enumerate() {
    std::vector<AdapterDescriptor> list;
    scan([&](const auto& d, auto&, auto&, Ports) {
        list.push_back(d);
        return false;
    });
    return list;
}
std::shared_ptr<IUsbDeviceHandle> LibusbTransport::open(const std::string& id) {
    std::shared_ptr<Handle> result;
    scan([&](const auto& d, Context& ctx, Device& h, Ports p) {
        if (d.id != id || !h)
            return false;
        // Never detach a kernel gs_usb owner. Open its SocketCAN interface instead.
        if (libusb_claim_interface(h.get(), 0))
            return true;
        if (p.ctrl && libusb_claim_interface(h.get(), p.ctrl)) {
            libusb_release_interface(h.get(), 0);
            return true;
        }
        result = std::make_shared<Handle>(ctx, std::move(h), p);
        return true;
    });
    return result;
}
} // namespace canopy
