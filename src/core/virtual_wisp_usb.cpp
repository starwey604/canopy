#include "bounded_queue.h"
#include "canopy/virtual_wisp_usb.h"
#include "canopy/ota_image.h"
#include "canopy/version.h"
#include "canopy/wisp_device_hooks.h"
#include "gs_wire.h"
#include "slot_wire.h"
extern "C" {
#include "ctrl_device.h"
}
#include <deque>
#include <thread>
namespace canopy {
using namespace std::chrono_literals;
namespace {
using Clock = std::chrono::steady_clock;
using Us = std::chrono::microseconds;
constexpr gs::gs_device_bt_const_extended limits{{gs::Fd | gs::HwTimestamp | gs::Identification |
                                                      gs::ListenOnly | gs::Loopback | gs::ExtendedTiming |
                                                      gs::State,
                                                  48000000,
                                                  {1, 256, 1, 128, 128, 1, 512, 1}},
                                                 {1, 32, 1, 16, 16, 1, 32, 1}};

struct Ep0 : wl_transport_t {
    wl_ctrl_device_t ctrl{};
    Ep0() {
        static const auto callbacks = [] {
            wl_transport_ops_t table{};
            table.attach = [](wl_transport_t* t, const wl_transport_attach_t* info) -> wl_err_t {
                auto& d = static_cast<Ep0*>(t)->ctrl;
                if (info->rx_wire_max > d.mtu || info->tx_wire_max > d.mtu)
                    return WL_ERR_FRAME_TOO_LONG;
                d.port = info->port;
                wl_ctrl_bus(&d, true, false);
                return WL_OK;
            };
            table.submit = [](wl_transport_t* t, const uint8_t* p, size_t n, wl_packet_token_t token) {
                return wl_ctrl_submit(&static_cast<Ep0*>(t)->ctrl, p, n, token);
            };
            table.service = [](wl_transport_t* t, uint32_t) -> wl_err_t {
                wl_ctrl_service(&static_cast<Ep0*>(t)->ctrl, true);
                return WL_OK;
            };
            table.take_link_loss = [](wl_transport_t* t) {
                return wl_ctrl_take_loss(&static_cast<Ep0*>(t)->ctrl);
            };
            return table;
        }();
        ops = &callbacks;
        ctrl.mtu = 256;
    }
    int transfer(wl_ctrl_request_t r, uint8_t* data) {
        if (r.type == WL_CTRL_IN)
            return wl_ctrl_in(&ctrl, 1, r, data, r.length);
        if (wl_ctrl_out(&ctrl, 1, r, nullptr, 0) || (r.length && wl_ctrl_out(&ctrl, 1, r, data, r.length)))
            return Stall;
        return r.length;
    }
};
} // namespace
struct VirtualWispUsbDevice::Impl : IWispDeviceHandler {
    struct Handle;
    VirtualProfile profile;
    TestGate gate;
    bool link_diag_reply{};
    std::mutex mutex;
    std::condition_variable cv;
    bool connected{}, quitting{}, started{}, bus_off{}, identified{};
    uint64_t generation{}, cancelled{};
    uint8_t tec{}, rec{};
    uint32_t flags{}, overruns{}, drop_every{}, rx_idx{}, hz{};
    VirtualCanBus bus;
    struct Packet {
        std::array<uint8_t, 80> bytes;
        size_t size;
    };
    BoundedQueue<Packet, 4096> incoming;
    Clock::time_point boot = Clock::now(), reboot_at{}, available{};
    Ep0 ep;
    wisp_device_node_t device{};
    std::optional<WispDeviceHooks> hooks;
    std::array<sched_slot_status_t, 8> slots{};
    std::array<Clock::time_point, 8> due{};
    uint8_t active{};
    uint32_t total_ok{}, total_err{}, resets{};
    ota_info_response_t ota{};
    uint32_t sequence{}, primary_size{32768};
    std::array<uint8_t, max_image_size> flash{};
    bool permanent{}, upgrade{};
    std::thread timer;

    Impl(VirtualProfile p, unsigned rate) : profile(p), hz(rate), bus(rate) {
        ota.img_confirmed = true;
        ota.slot0_ver = {0, 1, 0, 0};
        ota.max_image_bytes = max_image_size;
        ota.max_chunk_bytes = 192;
        ota.erase_block_bytes = 512;
        ota.swap_type = 1;
        if (profile == VirtualProfile::WispCanFd) {
            if (wisp_device_bind_instance(&device, 1, &ep) != WL_OK)
                throw std::runtime_error("Wisp node bind failed");
            hooks.emplace(device, *this);
        }
        timer = std::thread([this] { run(); });
    }
    ~Impl() override {
        gate.release_all();
        {
            std::lock_guard lock(mutex);
            quitting = true;
            cv.notify_all();
        }
        timer.join();
        if (hooks) {
            wl_ctrl_reset(&ep.ctrl);
            wl_node_close(&device.node, now_ms());
        }
    }
    uint64_t uptime() const { return std::chrono::duration_cast<Us>(Clock::now() - boot).count(); }
    uint32_t now_ms() const { return uptime() / 1000; }
    void step() {
        if (!hooks)
            return;
        auto err = wl_node_step(&device.node, now_ms());
        if (err != WL_OK && !wl_err_is_recoverable_frame(err))
            active = 0;
    }
    void stop() {
        started = false;
        active = 0;
        incoming.clear();
        bus.disarm();
        flags = 0;
        cv.notify_all();
    }
    void detach() {
        connected = false;
        stop();
        if (hooks) {
            wl_ctrl_bus(&ep.ctrl, false, false);
            step();
            step();
            if (ota.state == WISP_OTA_RECEIVING)
                abort(WISP_ABORTED);
        }
    }
    CanBusState state() const {
        if (!started)
            return CanBusState::Stopped;
        if (bus_off)
            return CanBusState::BusOff;
        auto n = std::max(tec, rec);
        return n >= 128  ? CanBusState::ErrorPassive
               : n >= 96 ? CanBusState::ErrorWarning
                         : CanBusState::ErrorActive;
    }
    void enqueue(CanFrame f, uint32_t echo = gs::rx_echo) {
        if (!started)
            return;
        if (incoming.full() ||
            (echo == gs::rx_echo && !f.error && drop_every && ++rx_idx % drop_every == 0)) {
            ++overruns;
            return;
        }
        f.timestamp_us = uptime();
        auto& packet = incoming.append();
        packet.size = gs::serialize_into({f, echo, bool(flags & gs::HwTimestamp)}, packet.bytes);
        cv.notify_all();
    }
    void emit_error() {
        CanFrame f{.id = bus_off ? 0x40u : 0x204u, .error = true, .dlc = 8};
        f.data[6] = tec;
        f.data[7] = rec;
        enqueue(f);
    }
    bool transmit(const CanFrame& f, uint32_t echo = gs::rx_echo) {
        if (!started || bus_off || (flags & gs::ListenOnly) || (f.fd && !(flags & gs::Fd)))
            return false;
        // CANnectivity only returns echo ID, channel and flags, not the CAN payload.
        if (echo != gs::rx_echo)
            enqueue(CanFrame{.fd = f.fd, .brs = f.brs}, echo);
        if (flags & gs::Loopback)
            enqueue(f);
        else
            bus.transmit(f, [this](const CanFrame& response) { enqueue(response); });
        return true;
    }
    void run() {
        std::unique_lock lock(mutex);
        auto last = Clock::now();
        while (!quitting) {
            auto now = Clock::now();
            if (ota.reboot_pending && now >= reboot_at)
                reset();
            if (connected)
                step(); // also enforces the 2 s lease with a silent host
            if (started) {
                bus.advance(std::chrono::duration<double>(now - last).count());
                if (!bus_off)
                    bus.poll_periodic(std::chrono::duration<double>(now.time_since_epoch()).count(),
                                      [this](const CanFrame& response) { enqueue(response); });
                for (int i = 0; i < 8; ++i)
                    if ((active & (1 << i)) && now >= due[i]) {
                        auto& s = slots[i];
                        if (transmit(slot_frame(s.cfg))) {
                            ++s.tx_ok;
                            ++total_ok;
                        } else {
                            ++s.tx_err;
                            ++total_err;
                        }
                        auto interval = Us(s.cfg.period_us);
                        due[i] = now + interval - (now - due[i]) % interval;
                    }
            }
            last = now;
            if (!connected && !ota.reboot_pending)
                cv.wait(lock);
            else
                cv.wait_for(lock, (active || (started && hz >= 500)) ? 250us : 1ms);
        }
    }
    int control(uint8_t type, uint8_t op, uint16_t value, uint16_t index, uint8_t* data, uint16_t len) {
        if (len && !data)
            return Stall;
        if (index == 1 && hooks) {
            int rc = ep.transfer({type, op, value, index, len}, data);
            step();
            step();
            return rc;
        }
        if (index || value)
            return Stall;
        auto reply = [&](auto v) -> int {
            auto bytes = gs::encode(v);
            if (type != 0xc1 || len != bytes.size())
                return Stall;
            std::copy(bytes.begin(), bytes.end(), data);
            return len;
        };
        if (type == 0xc1)
            switch (op) {
            case gs::DeviceConfig:
                return reply(gs::gs_device_config{{}, 0, 2, 1});
            case gs::BtConst:
                return reply(limits.base);
            case gs::BtConstExt:
                return reply(limits);
            case gs::Timestamp:
                return reply(uint32_t(uptime()));
            case gs::GetState:
                return reply(gs::gs_device_state{uint32_t(state()), rec, tec});
            default:
                return Stall;
            }
        if (type != 0x41)
            return Stall;
        switch (op) {
        case gs::HostFormat:
            if (len != 4 || le::u32(data) != 0xbeef)
                return Stall;
            break;
        case gs::Identify:
            if (len != 4)
                return Stall;
            identified = le::u32(data);
            break;
        case gs::BitTiming:
        case gs::DataBitTiming: {
            if (started || len != 20)
                return Stall;
            auto t = gs::decode<gs::gs_device_bittiming>(data);
            auto l = op == gs::BitTiming ? limits.base.nominal : limits.data;
            auto a = uint64_t(t.prop_seg) + t.phase_seg1;
            if (a < l.tseg1_min || a > l.tseg1_max || t.phase_seg2 < l.tseg2_min ||
                t.phase_seg2 > l.tseg2_max || !t.sjw || t.sjw > l.sjw_max || !t.brp || t.brp > l.brp_max)
                return Stall;
            break;
        }
        case gs::Mode: {
            if (len != 8)
                return Stall;
            auto m = gs::decode<gs::gs_device_mode>(data);
            if (!m.mode)
                stop();
            else if (m.mode == 1 && !started &&
                     !(m.flags & ~(gs::Fd | gs::ListenOnly | gs::Loopback | gs::HwTimestamp))) {
                flags = m.flags;
                started = true;
                bus.set_telemetry_hz(hz);
                cv.notify_all();
            } else
                return Stall;
            break;
        }
        default:
            return Stall;
        }
        return len;
    }
    void on_session_close(uint32_t, wl_session_close_reason_t) noexcept override {
        active = 0;
        if (ota.state == WISP_OTA_RECEIVING)
            abort(WISP_ABORTED);
    }
    wisp_status_t get_capabilities(const get_capabilities_request_t&, capabilities_t& out) noexcept override {
        auto v = ota.slot0_ver;
        out = {WISP_CAP_CAN_FD | WISP_CAP_HW_TIMESTAMP | WISP_CAP_ISO_POWER_GATE | WISP_CAP_PERIODIC_TX |
                   WISP_CAP_LINK_DIAG | WISP_CAP_ALIAS_STORE | WISP_CAP_MCUBOOT_INFO | WISP_CAP_FW_OTA,
               v.major,
               v.minor,
               uint8_t(v.revision),
               8,
               1,
               limits.base.fclk_can,
               1000000,
               512,
               max_image_size,
               65536,
               192};
        return 0;
    }
    std::array<char, 33> alias{};
    uint64_t identify_until{};
    wisp_status_t device_control(const device_control_request_t& in,
                                 device_control_response_t&) noexcept override {
        if (in.has_set_alias)
            std::copy_n(in.set_alias.data, in.set_alias.length + 1, alias.begin());
        if (in.has_identify_ms)
            identify_until =
                in.identify_ms == UINT16_MAX ? UINT64_MAX : uptime() + uint64_t(in.identify_ms) * 1000;
        return 0;
    }
    wisp_status_t get_device_info(const get_device_info_request_t&, device_info_t& out) noexcept override {
        if (alias.front())
            device_info_set_alias(&out, alias.data());
        device_info_set_uid(&out, "CANOPYDEMO01", 12);
        out.img_confirmed = ota.img_confirmed;
        out.active_slot = 0;
        out.uptime_ms = uptime() / 1000;
        out.timestamp_us = uptime();
        out.reset_count = resets;
        return 0;
    }
    wisp_status_t get_link_diag(const link_diag_request_t& in, link_diag_t& out) noexcept override {
        if (in.channel)
            return WISP_BAD_PARAM;
        link_diag_reply = true;
        out = {0,         uint8_t(state()),
               tec,       rec,
               started,   started,
               active,    total_ok,
               total_err, overruns,
               false,     0,
               false,     0,
               false,     0,
               false,     0};
        return 0;
    }
    wisp_status_t echo(const echo_request_t& in, echo_payload_t& out) noexcept override {
        return echo_payload_set_data(&out, in.data.data, in.data.length) ? 0 : WISP_BAD_PARAM;
    }
    wisp_status_t sched_set(const sched_set_request_t& c, sched_set_response_t&) noexcept override {
        if (c.slot >= 8 || c.channel || (c.flags & ~31) || !valid_period(c.period_us) || c.dlc > 15 ||
            c.data.length > 64 || (!(c.flags & WISP_SLOT_RTR) && c.data.length < can_dlc_to_len(c.dlc)) ||
            !valid_tx(slot_frame(c)))
            return WISP_BAD_PARAM;
        active &= ~(1 << c.slot);
        slots[c.slot] = {c, 0, 0};
        return 0;
    }
    wisp_status_t sched_get(const sched_slot_request_t& in, sched_slot_status_t& out) noexcept override {
        if (in.slot >= 8)
            return WISP_BAD_PARAM;
        out = slots[in.slot];
        out.cfg.slot = in.slot;
        return 0;
    }
    wisp_status_t sched_ctrl(const sched_ctrl_request_t& r, sched_ctrl_response_t&) noexcept override {
        if (r.action < 0 || r.action > WISP_SCHED_CLEAR)
            return WISP_BAD_PARAM;
        if (r.action == WISP_SCHED_START) {
            if (ota.state == WISP_OTA_RECEIVING)
                return WISP_BUSY;
            if (!started)
                return WISP_NET_DOWN;
        }
        for (int i = 0; i < 8; ++i)
            if (r.slot_mask & (1 << i)) {
                if (r.action == WISP_SCHED_START) {
                    if ((slots[i].cfg.flags & WISP_SLOT_ENABLED) && !(active & (1 << i))) {
                        due[i] = Clock::now() + Us(slots[i].cfg.period_us);
                        active |= 1 << i;
                    }
                } else {
                    active &= ~(1 << i);
                    if (r.action == WISP_SCHED_CLEAR)
                        slots[i] = {};
                }
            }
        cv.notify_all();
        return 0;
    }
    wisp_status_t reject(uint8_t reason) {
        ota.last_err = reason;
        return reason;
    }
    void abort(uint8_t reason) {
        ota.state = WISP_OTA_IDLE;
        ota.last_err = reason;
        sequence = 0;
        ota.expected_size = ota.bytes_written = ota.expected_crc32 = ota.actual_crc32 = 0;
    }
    wisp_status_t ota_info(const ota_info_request_t&, ota_info_response_t& out) noexcept override {
        out = ota;
        return 0;
    }
    wisp_status_t ota_begin(const ota_begin_request_t& r, ota_begin_response_t&) noexcept override {
        if (started || active)
            return reject(WISP_CAN_ACTIVE);
        if (ota.reboot_pending || !ota.img_confirmed)
            return reject(WISP_BAD_STATE);
        if (r.image_size < 32 || r.image_size > flash.size() || r.flags)
            return reject(WISP_BAD_PARAM);
        abort(0);
        upgrade = false;
        ota.slot1_valid = false;
        ota.swap_type = 1;
        ota.slot1_ver = {};
        ota.slot1_img_size = 0;
        ota.state = WISP_OTA_RECEIVING;
        ota.expected_size = r.image_size;
        ota.expected_crc32 = r.crc32;
        return 0;
    }
    wisp_status_t ota_write(const ota_write_request_t& r, ota_write_response_t&) noexcept override {
        gate.hit("ota_write_begin");
        gate.hit("ota_write_seq:" + std::to_string(r.seq));
        if (ota.state != WISP_OTA_RECEIVING)
            return reject(WISP_BAD_STATE);
        if (r.seq != sequence)
            return reject(WISP_BAD_SEQ);
        auto n = r.data.length;
        if (!n || n > 192 || n > ota.expected_size - ota.bytes_written)
            return reject(WISP_BAD_PARAM);
        if (!sequence && !parse_mcuboot_header({r.data.data, n}, ota.expected_size))
            return reject(WISP_BAD_HEADER);
        std::copy_n(r.data.data, n, flash.begin() + ota.bytes_written);
        ota.bytes_written += n;
        ++sequence;
        ota.last_err = 0;
        return 0;
    }
    wisp_status_t ota_finish(const ota_finish_request_t& r, ota_finish_response_t&) noexcept override {
        if (ota.state != WISP_OTA_RECEIVING || ota.bytes_written != ota.expected_size)
            return reject(WISP_BAD_STATE);
        auto bytes = std::span(flash).first(ota.bytes_written);
        ota.actual_crc32 = crc32_ieee(bytes);
        if (ota.actual_crc32 != ota.expected_crc32) {
            ota.state = WISP_OTA_ERROR;
            return reject(WISP_CRC_MISMATCH);
        }
        auto h = parse_mcuboot_image(bytes);
        if (!h) {
            ota.state = WISP_OTA_ERROR;
            return reject(WISP_BAD_HEADER);
        }
        ota.slot1_valid = true;
        ota.slot1_ver = h->ih_ver;
        ota.slot1_img_size = h->img_size;
        permanent = r.permanent;
        upgrade = true;
        ota.swap_type = permanent ? 3 : 2;
        ota.state = WISP_OTA_READY;
        ota.last_err = 0;
        return 0;
    }
    wisp_status_t ota_abort(const ota_abort_request_t&, ota_abort_response_t&) noexcept override {
        abort(0);
        return 0;
    }
    wisp_status_t ota_confirm(const ota_confirm_request_t&, ota_confirm_response_t&) noexcept override {
        ota.img_confirmed = true;
        if (!upgrade)
            ota.swap_type = 1;
        ota.last_err = 0;
        return 0;
    }
    wisp_status_t reboot(const reboot_request_t& r, reboot_response_t&) noexcept override {
        if (r.mode)
            return WISP_BAD_PARAM;
        gate.hit("ota_reboot");
        active = 0;
        if (ota.state == WISP_OTA_RECEIVING)
            abort(0);
        ota.reboot_pending = true;
        reboot_at = Clock::now() + 100ms;
        cv.notify_all();
        return 0;
    }
    void reset() {
        gate.hit("usb_disconnect");
        detach();
        if (upgrade || !ota.img_confirmed) {
            std::swap(ota.slot0_ver, ota.slot1_ver);
            std::swap(primary_size, ota.slot1_img_size);
            ota.img_confirmed = !upgrade || permanent;
        }
        ota.swap_type = ota.img_confirmed ? 1 : 4;
        abort(0);
        ota.reboot_pending = upgrade = false;
        slots = {};
        total_ok = total_err = overruns = tec = rec = 0;
        bus_off = false;
        identify_until = 0;
        ++resets;
        boot = Clock::now();
        available = boot + 80ms;
    }
};

// Handles carry a generation: closing a stale handle cannot reset a re-enumerated device.
struct VirtualWispUsbDevice::Impl::Handle final : IUsbDeviceHandle {
    std::shared_ptr<Impl> d;
    uint64_t id;
    explicit Handle(std::shared_ptr<Impl> p) : d(std::move(p)), id(d->generation) {}
    ~Handle() override { close(); }
    bool current() const { return d->connected && id == d->generation; }
    bool is_open() const override {
        std::lock_guard lock(d->mutex);
        return current();
    }
    int control_transfer(uint8_t type, uint8_t op, uint16_t val, uint16_t index, uint8_t* data, uint16_t len,
                         uint32_t) override {
        std::unique_lock lock(d->mutex);
        int result = current() ? d->control(type, op, val, index, data, len) : int(Disconnected);
        if (index == 1 && d->link_diag_reply) {
            d->link_diag_reply = false;
            lock.unlock(); // Delay this RPC response, not CAN traffic or unrelated USB endpoints.
            d->gate.hit("link_diag_reply");
        }
        return result;
    }
    int bulk_in(uint8_t ep, uint8_t* p, int len, uint32_t timeout) override {
        std::unique_lock lock(d->mutex);
        if (ep != in_endpoint() || !p || len < 0)
            return Stall;
        auto token = d->cancelled;
        auto ready = [&] { return !current() || token != d->cancelled || !d->incoming.empty(); };
        if (!timeout)
            d->cv.wait(lock, ready);
        else if (!d->cv.wait_for(lock, std::chrono::milliseconds(timeout), ready))
            return Timeout;
        if (!current())
            return Disconnected;
        if (token != d->cancelled)
            return Cancelled;
        const auto& packet = d->incoming.front();
        auto n = packet.size;
        if (len >= int(n))
            std::copy_n(packet.bytes.begin(), n, p);
        d->incoming.pop_front();
        return len < int(n) ? int(IoError) : int(n);
    }
    int bulk_out(uint8_t ep, const uint8_t* p, int len, uint32_t) override {
        std::lock_guard lock(d->mutex);
        if (!current())
            return Disconnected;
        if (ep != out_endpoint() || !p || len < 0)
            return Stall;
        auto h = gs::deserialize({p, size_t(len)});
        if (!h || h->echo_id == gs::rx_echo || !valid_tx(h->frame))
            return Stall;
        return d->transmit(h->frame, h->echo_id) ? len : int(IoError);
    }
    void cancel_io() override {
        std::lock_guard lock(d->mutex);
        if (current()) {
            ++d->cancelled;
            d->cv.notify_all();
        }
    }
    void close() override {
        std::lock_guard lock(d->mutex);
        if (current())
            d->detach();
    }
};
VirtualWispUsbDevice::VirtualWispUsbDevice(VirtualProfile p, unsigned hz)
    : impl_(std::make_shared<Impl>(p, hz)) {}
VirtualWispUsbDevice::~VirtualWispUsbDevice() { gate().release_all(); }
AdapterDescriptor VirtualWispUsbDevice::descriptor() const {
    if (impl_->profile == VirtualProfile::WispCanFd)
        return {"virtual://wispcan-fd",
                "Virtual WispCAN FD (Demo)",
                BackendKind::VirtualWispCanFd,
                wisp_usb_vid,
                wisp_usb_pid,
                "CANOPYDEMO01",
                true,
                true};
    return {"virtual://generic-gsusb",
            "Virtual Generic gs_usb",
            BackendKind::VirtualGenericGsUsb,
            0x1d50,
            0x606f,
            "GENERIC",
            false,
            true};
}
std::shared_ptr<IUsbDeviceHandle> VirtualWispUsbDevice::open() {
    std::lock_guard lock(impl_->mutex);
    if (impl_->connected || Clock::now() < impl_->available || impl_->ota.reboot_pending)
        return {};
    impl_->connected = true;
    ++impl_->generation;
    if (impl_->hooks)
        wl_ctrl_bus(&impl_->ep.ctrl, true, false);
    impl_->cv.notify_all();
    return std::make_shared<Impl::Handle>(impl_);
}
bool VirtualWispUsbDevice::identifying() const {
    std::lock_guard lock(impl_->mutex);
    return impl_->uptime() < impl_->identify_until;
}
bool VirtualWispUsbDevice::present() const {
    std::lock_guard lock(impl_->mutex);
    return Clock::now() >= impl_->available;
}
TestGate& VirtualWispUsbDevice::gate() { return impl_->gate; }
uint64_t VirtualWispUsbDevice::bus_tx_count() const {
    std::lock_guard lock(impl_->mutex);
    return impl_->bus.transmissions();
}
void VirtualWispUsbDevice::set_telemetry_hz(unsigned hz) {
    std::lock_guard lock(impl_->mutex);
    impl_->hz = hz;
    impl_->bus.set_telemetry_hz(hz);
}
bool VirtualWispUsbDevice::inject_dji_fault(uint32_t rx_id, uint8_t code) {
    std::lock_guard lock(impl_->mutex);
    return impl_->bus.inject_dji_fault(rx_id, code);
}
bool VirtualWispUsbDevice::set_dji_gm6020_mode(uint8_t id, DjiDriveMode mode) {
    std::lock_guard lock(impl_->mutex);
    return impl_->bus.set_dji_gm6020_mode(id, mode);
}
uint64_t VirtualWispUsbDevice::dji_voltage_warnings() const {
    std::lock_guard lock(impl_->mutex);
    return impl_->bus.dji_voltage_warnings();
}
void VirtualWispUsbDevice::add_node(std::unique_ptr<IVirtualBusNode> node) {
    std::lock_guard lock(impl_->mutex);
    impl_->bus.add_node(std::move(node));
}
void VirtualWispUsbDevice::inject_bus_off(bool b) {
    std::lock_guard lock(impl_->mutex);
    impl_->bus_off = b;
    impl_->emit_error();
}
void VirtualWispUsbDevice::inject_error_counters(uint8_t t, uint8_t r) {
    std::lock_guard lock(impl_->mutex);
    impl_->tec = t;
    impl_->rec = r;
    impl_->emit_error();
}
void VirtualWispUsbDevice::inject_rx_overruns(uint32_t n) {
    std::lock_guard lock(impl_->mutex);
    impl_->overruns += n;
}
void VirtualWispUsbDevice::inject_rx_drop_every(uint32_t n) {
    std::lock_guard lock(impl_->mutex);
    impl_->drop_every = n;
    impl_->rx_idx = 0;
}
void VirtualWispUsbDevice::simulate_usb_disconnect() {
    gate().hit("usb_disconnect");
    gate().release_all();
    std::lock_guard lock(impl_->mutex);
    impl_->detach();
    impl_->available = Clock::time_point::max();
}
void VirtualWispUsbDevice::simulate_usb_reconnect() {
    std::lock_guard lock(impl_->mutex);
    impl_->available = {};
}
VirtualUsbTransport::VirtualUsbTransport()
    : devices_{std::make_shared<VirtualWispUsbDevice>(),
               std::make_shared<VirtualWispUsbDevice>(VirtualProfile::GenericGsUsb)} {}
VirtualUsbTransport::VirtualUsbTransport(std::shared_ptr<VirtualWispUsbDevice> d) : devices_{std::move(d)} {}
std::shared_ptr<VirtualWispUsbDevice> VirtualUsbTransport::device(const std::string& id) const {
    for (auto& d : devices_)
        if (d->descriptor().id == id)
            return d;
    return {};
}
std::vector<AdapterDescriptor> VirtualUsbTransport::enumerate() {
    std::vector<AdapterDescriptor> list;
    for (auto& d : devices_)
        if (d->present())
            list.push_back(d->descriptor());
    return list;
}
std::shared_ptr<IUsbDeviceHandle> VirtualUsbTransport::open(const std::string& id) {
    auto d = device(id);
    return d ? d->open() : nullptr;
}
} // namespace canopy
