#include "canopy/session.h"
#include "check.h"
#include "slcan_codec.h"
#include <future>
#ifdef __linux__
#include <poll.h>
#include <pty.h>
#include <unistd.h>
#endif

using namespace canopy;
namespace {
void codec() {
    for (char type : std::string("tTrRdDbB")) {
        for (auto length : {0, 8, 9, 12, 16, 64}) {
            CanFrame f{};
            f.extended = std::isupper(type) != 0;
            f.id = f.extended ? 0x1abcdef0 : 0x7ab;
            f.rtr = type == 'r' || type == 'R';
            f.brs = type == 'b' || type == 'B';
            f.fd = f.brs || type == 'd' || type == 'D';
            if (!f.fd && length > 8)
                continue;
            f.dlc = static_cast<uint8_t>(length);
            f.data.fill(0xaf); // padding must not leak the tail of this array
            auto encoded = encode_slcan_frame(f);
            CHECK(encoded && encoded->front() == type && encoded->back() == '\r');
            std::string expected(1, type);
            expected += f.extended ? "1ABCDEF0" : "7AB";
            expected += "0123456789ABCDEF"[can_len_to_dlc(length)];
            if (!f.rtr) {
                for (int i = 0; i < length; ++i)
                    expected += "AF";
                for (int i = length; i < can_dlc_to_len(can_len_to_dlc(length)); ++i)
                    expected += "00";
            }
            CHECK(*encoded == expected + "\r");
            std::transform(expected.begin() + 1, expected.end(), expected.begin() + 1,
                           [](char c) { return char(std::tolower(c)); });
            for (auto suffix : {"", "fE42"}) {
                auto rx = decode_slcan_line(expected + suffix);
                CHECK(rx && rx->id == f.id && rx->extended == f.extended && rx->fd == f.fd &&
                      rx->brs == f.brs && rx->rtr == f.rtr && rx->dlc == can_dlc_to_len(can_len_to_dlc(length)));
                for (int i = 0; !f.rtr && i < rx->dlc; ++i)
                    CHECK(rx->data[i] == (i < length ? 0xaf : 0));
            }
        }
    }
    for (auto line : {"", "\a", "\r", "\n", "V1234", "t", "t100Q", "t123911", "rFFF0",
                      "R200000000", "t10010G", "b2229AA", "t1001FF0", "t1001FF123Z", "r123211"})
        CHECK(!decode_slcan_line(line));
    CHECK(!encode_slcan_frame({.id = 0x800}));
    CHECK(!encode_slcan_frame({.fd = true, .rtr = true}));
    unsigned n = 0;
    for (unsigned rate : {10, 20, 50, 100, 125, 250, 500, 800, 1000})
        CHECK(slcan_nominal_cmd(rate * 1000) == std::format("S{}\r", n++));
    for (unsigned rate : {1, 2, 4, 5, 8})
        CHECK(slcan_data_cmd(rate * 1000000) == std::format("Y{}\r", rate));
}

void descriptors() {
    astrial::SerialInfo info{"COM5", "", 0, 0, "UNIT", ""};
    auto known = [&](uint16_t vid, uint16_t pid, std::string name, bool fd) {
        info.vendor_id = vid;
        info.product_id = pid;
        auto d = classify_slcan_port(info);
        CHECK(d && d->id == "slcan://COM5" && d->display_name == name + " (COM5)" && d->supports_fd == fd);
        CHECK(d->kind == BackendKind::Slcan && !d->has_wisp_ext && d->vid == vid && d->pid == pid &&
              d->serial == "UNIT");
    };
    known(0x16d0, 0x117e, "CANable 2.0", true);
    known(0xad50, 0x60c4, "CANable", false);
    known(0x04d8, 0x0a0b, "USBtin", false);
    known(0x1d50, 0x606f, "CANable slcan", false);
    info.vendor_id = info.product_id = 0;
    CHECK(!classify_slcan_port(info));
    info.port_name = "/dev/ttyACM0";
    for (auto token : {"CANable2", "CANable", "SLCAN", "CANtact", "USBtin"}) {
        info.manufacturer = token;
        auto d = classify_slcan_port(info);
        CHECK(d && d->id == "slcan:///dev/ttyACM0" && d->supports_fd == (info.manufacturer == "CANable2"));
    }
    for (auto probe : {"DAPLink", "CMSIS-DAP", "ST-LINK", "J-Link"}) {
        info.description = probe;
        CHECK(!classify_slcan_port(info));
    }
    info.description = "CANable2";
    info.vendor_id = 0x0d28;
    info.product_id = 0x0204;
    CHECK(!classify_slcan_port(info));
}
#ifdef __linux__
// Only substitute discovery: every byte uses the production backend and Astrial.
struct PtyAdapter : ISlcanBackend {
    SlcanBackend backend;
    int master{-1}, slave{-1};
    AdapterDescriptor adapter;
    PtyAdapter() {
        char port[256]{};
        CHECK(openpty(&master, &slave, port, nullptr, nullptr) == 0);
        adapter = *classify_slcan_port({port, "CANable2", 0x16d0, 0x117e, "PTY", ""});
    }
    ~PtyAdapter() override {
        backend.close();
        unplug();
        ::close(slave);
    }
    void unplug() {
        if (master >= 0)
            ::close(master);
        master = -1;
    }
    std::vector<AdapterDescriptor> enumerate() override { return {adapter}; }
    bool open(const std::string& id, CanBitrateConfig cfg) override { return backend.open(id, cfg); }
    void close() override { backend.close(); }
    int send(const CanFrame& f) override { return backend.send(f); }
    int receive(CanFrame& f, uint32_t ms) override { return backend.receive(f, ms); }
    uint64_t take_rx_drops() override { return backend.take_rx_drops(); }
    bool is_open() const override { return backend.is_open(); }
    void expect(std::string_view bytes) {
        while (!bytes.empty()) {
            pollfd fd{master, POLLIN, 0};
            CHECK(poll(&fd, 1, 1000) == 1);
            char buf[256];
            auto n = read(master, buf, std::min(sizeof buf, bytes.size()));
            CHECK(n > 0 && bytes.starts_with(std::string_view(buf, n)));
            bytes.remove_prefix(n);
        }
    }
    void inject(std::string_view bytes) {
        while (!bytes.empty()) {
            auto n = write(master, bytes.data(), bytes.size());
            CHECK(n > 0);
            bytes.remove_prefix(n);
        }
    }
};
void serial_and_session() {
    auto port = std::make_shared<PtyAdapter>();
    auto& id = port->adapter.id;
    CHECK(port->open(id, {.listen_only = true}));
    port->expect("C\rS8\rL\r");
    CanFrame f{};
    CHECK(port->receive(f, 5) == Timeout && port->send(f) < 0);
    std::string burst;
    for (unsigned i = 0; i < 4098; ++i)
        burst += "t1000\r";
    port->inject(burst);
    uint64_t drops = 0;
    eventually([&] { return (drops += port->take_rx_drops()) == 2; });
    for (unsigned i = 0; i < 4096; ++i)
        CHECK(port->receive(f, 0) == 1 && f.id == 0x100);
    auto waiter = std::async(std::launch::async, [&] { return port->receive(f, 5000); });
    CHECK(waiter.wait_for(5ms) == std::future_status::timeout);
    port->close();
    port->expect("C\r");
    CHECK(waiter.wait_for(500ms) == std::future_status::ready && waiter.get() == Disconnected);

    CanopySession session(std::make_shared<VirtualUsbTransport>(), {}, {}, 256, port);
    CHECK(!session.connect(id, {.loopback = true}) && session.snapshot().banner.contains("loopback"));
    CHECK(!session.connect(id, {.nominal_bitrate = 123}) && session.snapshot().banner.contains("123"));
    CHECK(!session.connect(id, {.data_bitrate = 3000000, .fd = true}) && session.snapshot().banner.contains("3000000"));
    CHECK(session.connect(id, {.nominal_bitrate = 500000, .fd = true}));
    port->expect("C\rS6\rY5\rO\r");
    CanFrame tx{.id = 0x321, .fd = true, .brs = true, .dlc = 1, .data = {0xef}};
    CHECK(session.send_frame(tx));
    port->expect("b3211EF\r");
    port->inject("\r\nV1234\r" + std::string(300, 'x') + "t1230\r\aT0000ab");
    port->inject("cd1fe1234\r\n");
    eventually([&] { return session.trace().size() == 2; });
    auto trace = session.trace();
    CHECK(trace[0].source == FrameSource::HostTx && trace[0].id == tx.id && trace[0].data[0] == 0xef);
    CHECK(trace[1].source == FrameSource::Rx && trace[1].extended && trace[1].id == 0xabcd &&
          trace[1].data[0] == 0xfe);
    CHECK(trace[0].timestamp_us > 0 && trace[1].timestamp_us >= trace[0].timestamp_us);
    auto motor = session.bind_motor("PTY motor", DeviceProfile::dm4310(), 1, 0x11);
    CHECK(motor && session.set_motor_enabled(motor, true));
    port->expect("t0018FFFFFFFFFFFFFFFC\r");
    CHECK(session.configure_slot(0, {tx, 5000}) && session.control_slots(WISP_SCHED_START, 1));
    port->expect("b3211EF\r");
    port->unplug();
    eventually([&] { return !session.snapshot().connected; });
    auto s = session.snapshot();
    CHECK(!s.slots[0].active && !s.motors[0].enabled && !port->is_open());
}
#endif
}
int main() try {
    codec();
    descriptors();
#ifdef __linux__
    serial_and_session();
#endif
}
TEST_END
