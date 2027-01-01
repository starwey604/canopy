#include "canopy/session.h"
#include "canopy/devices/lingkong.h"
#include "canopy/devices/cubemars.h"
#include "canopy/devices/robstride.h"
#include "canopy/devices/dji_rm.h"
#include "canopy/gs_usb.h"
#include "canopy/wisp_ext_client.h"
#include "canopy/ota_image.h"
#include "slot_wire.h"
#include "ota_reconnect.h"
#include <wispcan/device.hpp>
#include <bit>
#include <future>
#ifdef _WIN32
#include <windows.h>
#include <mmsystem.h>
#endif

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <map>
#include <thread>
#include <utility>

namespace canopy {
using namespace std::chrono_literals;
namespace {
using Clock = std::chrono::steady_clock;
using Us = std::chrono::microseconds;
uint64_t now_us() { return std::chrono::duration_cast<Us>(Clock::now().time_since_epoch()).count(); }
void require(bool ok, const char* message) {
    if (!ok)
        throw std::runtime_error(message);
}
wispcan::CanFrame to_sdk(const CanFrame& f) {
    return {.id = f.id,
            .data = f.data,
            .len = f.dlc,
            .extended = f.extended,
            .rtr = f.rtr,
            .fd = f.fd,
            .brs = f.brs};
}
CanFrame from_sdk(const wispcan::CanFrame& f) {
    return {.id = f.id,
            .extended = f.extended,
            .fd = f.fd,
            .brs = f.brs,
            .rtr = f.rtr,
            .dlc = f.len,
            .data = f.data,
            .timestamp_us = f.timestamp_us};
}
class TimerResolution {
public:
    void update([[maybe_unused]] bool needed) {
#ifdef _WIN32
        if (needed && !active_)
            active_ = timeBeginPeriod(1) == TIMERR_NOERROR;
        if (!needed && active_) {
            timeEndPeriod(1);
            active_ = false;
        }
#endif
    }
    ~TimerResolution() { update(false); }

private:
#ifdef _WIN32
    bool active_{};
#endif
};
bool same_version(image_version_t a, image_version_t b) {
    return a.major == b.major && a.minor == b.minor && a.revision == b.revision && a.build_num == b.build_num;
}
} // namespace

// The owner lock serializes transitions and TX. Bulk reads never take it;
// publication and trace access never wait for a control transfer.
struct CanopySession::Impl {
    std::shared_ptr<IUsbTransport> usb;
#if CANOPY_HAS_VIRTUAL_BACKEND
    std::shared_ptr<VirtualUsbTransport> demos;
#endif
    std::shared_ptr<ISocketCanBackend> socket;
    std::shared_ptr<ISlcanBackend> slcan;
    std::shared_ptr<IUsbDeviceHandle> handle;
    std::unique_ptr<GsUsbClient> gs;
    std::unique_ptr<WispExtClient> ext;
    std::unique_ptr<wispcan::WispDevice> native;
    bool injected_usb;
    bool socket_open{}, slcan_open{};
    std::mutex owner, publication, rx_mutex, trace_mutex, join_mutex;
    std::thread::id worker_id;
    std::condition_variable wake;
    std::atomic_bool shutdown{}, cancel_upload{}, emergency{}, lost{}, reader_stop{}, diag_stop{};
    std::atomic_uint64_t drops{}, safety_epoch{};
    std::atomic_uint32_t waiting_commands{};
    std::thread reader;
    std::vector<CanFrame> incoming, batch, history;
    std::deque<std::packaged_task<bool()>> commands;
    size_t capacity;
    SessionSnapshot s;
    std::shared_ptr<const SessionSnapshot> published;
    std::function<void()> notify;
    bool changed{}, pending_notify{};
    std::map<FrameKey, size_t> index;
    DeviceRegistry registry;
    std::map<uint64_t, std::unique_ptr<IDeviceDriver>> drivers;
    TxBusContext control_tx = context();
    std::vector<DiscoveryCandidate> candidates;
    Us interval{};
    Clock::time_point control_next_at{}, control_last_at{};
    TimerResolution resolution;
    uint64_t next_instance_id{1};
    uint64_t bus_stamp{}, bus_sampled_at{};
    std::array<Clock::time_point, 8> due{};
    Clock::time_point sample_start{}, publish_at{}, notify_at{};
    double busy_seconds{}, rx{}, tx{};
    std::vector<uint8_t> image;
    image_version_t expected{};
    std::array<uint8_t, 12> upgrade_uid{};
    bool permanent{};
    uint16_t expected_pid{};
    uint32_t seq{};
    Clock::time_point retry_at{}, deadline{};
    struct DiagnosticSample {
        link_diag_t diag{};
        std::array<std::optional<SlotState>, 8> slots{};
        std::exception_ptr error;
    };
    std::mutex diag_ctrl_mu;
    std::condition_variable diag_cv;
    bool diag_allowed{}, diag_in_flight{};
    unsigned diag_pause_depth{}; // owner thread only
    link_diag_t diag_baseline{};
    uint8_t last_sampled_mask{}; // stop_all clears the live mask before the final slot counts arrive
    std::optional<DiagnosticSample> pending_diag;
    std::thread diag_worker, worker;

    Impl(std::shared_ptr<IUsbTransport> u, [[maybe_unused]] std::shared_ptr<VirtualWispUsbDevice> demo,
         std::shared_ptr<ISocketCanBackend> sock, size_t cap, std::shared_ptr<ISlcanBackend> serial,
         DeviceRegistry reg)
        : usb(u ? u : std::make_shared<AstrialUsbTransport>()),
          socket(sock ? sock : std::make_shared<SocketCanBackend>()),
          slcan(serial ? std::move(serial)
                : u    ? nullptr
                       : std::make_shared<SlcanBackend>()),
          injected_usb(bool(u)), capacity(cap), registry(std::move(reg)) {
        history.resize(cap);
        incoming.reserve(8192);
        batch.reserve(8192);
#if CANOPY_HAS_VIRTUAL_BACKEND
        demos = std::dynamic_pointer_cast<VirtualUsbTransport>(usb);
        if (!demos && demo)
            demos = std::make_shared<VirtualUsbTransport>(std::move(demo));
#if CANOPY_ENABLE_VIRTUAL_ADAPTERS
        if (!demos)
            demos = std::make_shared<VirtualUsbTransport>();
#endif
#endif
        publish();
        diag_worker = std::thread([this] { poll_diagnostics(); });
        worker = std::thread([this] { run(); });
        worker_id = worker.get_id();
    }
    ~Impl() {
        if (worker.joinable()) {
            shutdown = true;
            wake.notify_all();
            worker.join();
        }
        if (diag_worker.joinable()) {
            {
                std::lock_guard lock(diag_ctrl_mu);
                diag_stop = true;
            }
            diag_cv.notify_all();
            diag_worker.join();
        }
        if (reader.joinable()) {
            reader_stop = true;
            reader.join();
        }
    }
    std::vector<AdapterDescriptor> enumerate() const {
        std::vector<AdapterDescriptor> list;
#if CANOPY_HAS_VIRTUAL_BACKEND
        if (demos && demos != usb)
            list = demos->enumerate();
#endif
        auto append = [&](auto other) { list.insert(list.end(), other.begin(), other.end()); };
        append(usb->enumerate());
        append(socket->enumerate());
        if (slcan)
            append(slcan->enumerate());
        if (!injected_usb) {
            try {
                for (const auto& a : wispcan::WispDevice::enumerate(true)) {
                    if (a.vid != wisp_usb_vid)
                        continue;
                    if (a.kind == wispcan::BackendKind::WispNative && a.pid == wisp_native_pid) {
                        list.push_back({a.id,
                                        a.alias.empty() ? "WispCAN FD Native " + a.serial
                                                        : a.alias + " (" + a.serial + ")",
                                        BackendKind::UsbWispNative, a.vid, a.pid, a.serial, true, true,
                                        a.wisp_ext_interface, a.in_endpoint, a.out_endpoint, a.alias});
                    } else if (a.pid == wisp_usb_pid && !a.alias.empty()) {
                        for (auto& d : list)
                            if ((d.kind == BackendKind::UsbGsUsb || d.kind == BackendKind::SocketCan) &&
                                d.vid == a.vid && d.pid == a.pid &&
                                (d.id == a.id || (!a.serial.empty() && d.serial == a.serial))) {
                                d.alias = a.alias;
                                d.display_name = a.alias + " (" + d.display_name + ")";
                            }
                    }
                }
            } catch (const std::exception&) {
                // SDK discovery is optional; keep legacy and virtual adapters available.
            }
        }
        return list;
    }
    void release_gates() {
#if CANOPY_HAS_VIRTUAL_BACKEND
        if (!demos)
            return;
        for (auto id : {"virtual://wispcan-fd", "virtual://generic-gsusb"})
            if (auto d = demos->device(id))
                d->gate().release_all();
#endif
    }
    void publish() {
        s.devices.clear();
        s.motors.clear();
        for (auto& [id, d] : drivers) {
            auto state = d->snapshot();
            auto claims = d->claimed_tx_slots();
            auto rx = d->claimed_rx_ids();
            s.devices.push_back({id, std::string(d->family_id()), std::string(d->model()),
                                 std::string(d->name()), d->binding_summary(), d->enabled(), d->faulted(),
                                 std::string(d->disarmed_reason()), std::string(d->fault_text()), state,
                                 d->telemetry_stream(), {claims.begin(), claims.end()}, {rx.begin(), rx.end()}});
            if (d->family_id() == "damiao") {
                auto& m = *std::static_pointer_cast<const DamiaoState>(state);
                s.motors.push_back({id, m.name, m.profile, m.tx_id, m.rx_id, m.enabled, m.disarmed_reason,
                                    m.target, m.telemetry});
            }
        }
        s.discoveries.clear();
        s.discovered_devices.clear();
        for (auto& c : candidates) {
            if (c.family_id == "damiao") {
                auto cfg = std::static_pointer_cast<const DamiaoBindConfig>(c.bind_config);
                s.discovered_devices.push_back({cfg->rx_id, uint8_t(cfg->tx_id)});
            }
            auto family = registry.find(c.family_id);
            c.bound = family && std::ranges::any_of(drivers, [&](auto& pair) {
                          return family->matches_candidate(*pair.second, c);
                      });
            s.discoveries.push_back(c);
        }
        auto copy = std::make_shared<const SessionSnapshot>(s);
        {
            std::lock_guard lock(publication);
            copy.swap(published);
        }
        changed = false;
        pending_notify = true;
        if (Clock::now() >= publish_at)
            publish_at = Clock::now() + 25ms;
    }
    bool upgrading() const {
        return s.ota_phase == OtaPhase::Uploading || s.ota_phase == OtaPhase::Rebooting;
    }
    template <class F> bool command(F fn, bool maintenance = false) {
        // A call queued behind a stop or a reconnect belongs to the old bus.
        auto epoch = safety_epoch.load();
        if (!maintenance && emergency)
            return false;
        auto execute = [&] {
            if (shutdown || (!maintenance && (upgrading() || emergency || epoch != safety_epoch)))
                return false;
            bool ok = true;
            try {
                fn();
            } catch (const std::exception& e) {
                s.banner = e.what();
                ok = false;
            }
            publish();
            return ok;
        };
        const bool on_worker = std::this_thread::get_id() == worker_id;
        if (!on_worker)
            waiting_commands.fetch_add(1, std::memory_order_relaxed);
        std::unique_lock lock(owner);
        if (!on_worker)
            waiting_commands.fetch_sub(1, std::memory_order_relaxed);
        if (shutdown)
            return false;
        if (on_worker)
            return execute(); // reentrant notify callback
        std::packaged_task<bool()> task(execute);
        auto result = task.get_future();
        commands.push_back(std::move(task));
        wake.notify_all();
        lock.unlock();
        return result.get();
    }
    void reset_frames() {
        {
            std::lock_guard lock(rx_mutex);
            incoming.clear();
        }
        {
            std::lock_guard lock(trace_mutex);

            s.trace_size = s.trace_sequence = 0;
            ++s.capture_epoch;
        }
        s.rows.clear();
        index.clear();
        rx = tx = busy_seconds = 0;
        sample_start = Clock::now();
        s.host_rx_drops = 0;
        drops = 0;
        s.sparkline = {};
    }
    void observe(CanFrame f, uint32_t count = 1, double period = 0) {
        FrameKey key{f.id, f.extended, f.source, f.slot_index};
        auto [it, fresh] = index.try_emplace(key, s.rows.size());
        if (fresh)
            s.rows.emplace_back().decoded_summary.reserve(128);
        auto& row = s.rows[it->second];
        row.key = key;
        auto now = now_us();
        if (f.source != FrameSource::McuSlot) {
            bus_stamp = f.timestamp_us;
            bus_sampled_at = now;
        }
        if (period)
            row.period_ms = period;
        else if (!fresh && f.timestamp_us >= row.latest.timestamp_us)
            row.period_ms = (f.timestamp_us - row.latest.timestamp_us) / 1000.;
        for (unsigned i = 0; i < f.dlc; ++i)
            if (fresh || i >= row.latest.dlc || row.latest.data[i] != f.data[i])
                row.byte_changed_us[i] = now;
        row.latest = f;
        row.count += count;
        if (f.source == FrameSource::Rx) {
            registry.probe_rx(f, candidates);
            row.decoded_summary.clear();
            bool decoded = false;
            for (auto& [id, d] : drivers) {
                bool armed = d->enabled();
                decoded |= d->on_rx_frame(f, row.decoded_summary);
                // RX can trip protection between deadlines, even on a 50 ms control period.
                if (armed && !d->enabled() && d->faulted() &&
                    (d->family_id() == "robstride" || d->family_id() == "cybergear" ||
                     d->family_id() == "cubemars")) {
                    auto stop = context(true);
                    d->disarm("电机故障已保护", true, stop);
                    require(stop.flush(), "Protection stop failed");
                }
            }
            if (!decoded)
                registry.decode_frame_summary(f, row.decoded_summary);
        } else if (f.source == FrameSource::HostTx) {
            row.decoded_summary.clear();
            registry.decode_frame_summary(f, row.decoded_summary);
        }
        if (f.source == FrameSource::McuSlot) {
            auto& slot = s.slots.at(f.slot_index);
            row.decoded_summary = "MCU Slot " + std::to_string(f.slot_index) + " OK " +
                                  std::to_string(slot.tx_ok) + " ERR " + std::to_string(slot.tx_err);
        }
        changed = true;
        if (!count)
            return;
        // MCU completions are sampled, not individual USB frames. Never fabricate trace echoes.
        if (f.source != FrameSource::McuSlot && capacity) {
            std::lock_guard lock(trace_mutex);
            history[s.trace_sequence % capacity] = f;
            ++s.trace_sequence;
            s.trace_size = std::min<uint64_t>(s.trace_sequence, capacity);
        }
        (f.source == FrameSource::HostTx || f.source == FrameSource::McuSlot ? tx : rx) += count;
        auto nominal = s.config.nominal_bitrate;
        double data_bits = (f.rtr ? 0 : 8 * f.dlc) + (f.fd ? 22 : 0);
        busy_seconds += count * ((47. + (f.extended ? 20 : 0)) / nominal +
                                 data_bits / (f.brs ? s.config.data_bitrate : nominal));
    }
    void sample(Clock::time_point now) {
        double elapsed = std::chrono::duration<double>(now - sample_start).count();
        if (elapsed < 1)
            return;
        auto& buf = s.sparkline;
        std::rotate(buf.begin(), buf.begin() + 1, buf.end());
        buf.back() = {std::min(100., 100 * busy_seconds / elapsed), rx / elapsed, tx / elapsed};
        sample_start = now;
        rx = tx = busy_seconds = 0;
        changed = true;
    }
    // Caller holds rx_mutex. All transports share the same queue and overflow counter.
    void queue_frame(const CanFrame& f) {
        if (incoming.size() < 8192)
            incoming.push_back(f);
        else
            ++drops;
    }
    void start_reader() {
        lost = false;
        reader_stop = false;
        reader = std::thread([this] {
            if (native) {
                uint64_t overflows = 0;
                try {
                    while (!reader_stop.load(std::memory_order_relaxed)) {
                        auto batch = native->receive_batch(63, 20000);
                        auto total = native->stats().rx_overflows;
                        drops += total - overflows;
                        overflows = total;
                        if (batch.empty())
                            continue;
                        std::lock_guard lock(rx_mutex);
                        for (const auto& f : batch) {
                            queue_frame(from_sdk(f));
                        }
                        wake.notify_all();
                    }
                } catch (const std::exception&) {
                    lost = true;
                    wake.notify_all();
                }
                return;
            }
            while (!reader_stop.load(std::memory_order_relaxed)) {
                CanFrame f;
                int rc = gs         ? gs->receive(f, 50)
                         : slcan_open ? slcan->receive(f, 50)
                                      : socket->receive(f, 50);
                if (reader_stop.load(std::memory_order_relaxed))
                    break;
                if (rc == Timeout || !rc)
                    continue;
                if (rc == Disconnected || rc == Cancelled) {
                    lost = true;
                    wake.notify_all();
                    break;
                }
                if (rc < 0 || f.dlc > 64) {
                    ++drops;
                    std::this_thread::sleep_for(1ms);
                    continue;
                }
                {
                    std::lock_guard lock(rx_mutex);
                    queue_frame(f);
                }
                wake.notify_all();
            }
        });
    }
    void stop_reader() {
        if (reader.joinable()) {
            reader_stop = true;
            if (gs)
                gs->cancel_io();
            else if (socket_open) {
                socket->close();
                socket_open = false;
            }
        }
        if (slcan_open)
            slcan->close(); // Wake receive() before joining; keep the reader's selector stable.
        if (reader.joinable())
            reader.join();
        slcan_open = false;
        std::lock_guard lock(rx_mutex);
        incoming.clear();
        lost = false;
    }
    void receive() {
        batch.clear();
        {
            std::lock_guard lock(rx_mutex);
            batch.swap(incoming);
        }
        for (const auto& f : batch)
            observe(f);
        auto transport_drops = handle ? handle->take_rx_drops() : slcan_open ? slcan->take_rx_drops() : 0;
        if (auto n = drops.exchange(0) + transport_drops) {
            s.host_rx_drops += n;
            changed = true;
        }
    }
    bool transmit(const CanFrame& f) {
        if (!s.channel_started || s.config.listen_only || !valid_tx(f) || (f.fd && !s.config.fd))
            return false;
        if (native || slcan_open) {
            if (native)
                native->send(to_sdk(f));
            else if (slcan->send(f) <= 0)
                return false;
            auto echo = f;
            echo.source = FrameSource::HostTx;
            echo.timestamp_us = native ? bus_stamp + (now_us() - bus_sampled_at) : now_us();
            std::lock_guard lock(rx_mutex);
            queue_frame(echo);
            wake.notify_all();
            return true;
        }
        return (gs ? gs->send(f) : socket->send(f)) > 0;
    }
    void send(const CanFrame& f) { require(!emergency && !lost && transmit(f), "CAN transmit failed"); }
    TxBusContext context(bool safety = false) {
        return TxBusContext([this, safety](std::span<const CanFrame> frames) {
            if (!safety && (lost || emergency || shutdown))
                return false;
            if (native && frames.size() > 1) {
                std::array<wispcan::CanFrame, 48> wire;
                for (size_t i = 0; i < frames.size(); ++i) {
                    auto& f = frames[i];
                    if (!s.channel_started || s.config.listen_only || !valid_tx(f) || (f.fd && !s.config.fd))
                        return false;
                    wire[i] = to_sdk(f);
                }
                native->send_batch(std::span(wire).first(frames.size()));
                auto stamp = bus_stamp + (now_us() - bus_sampled_at);
                for (auto f : frames) {
                    f.source = FrameSource::HostTx;
                    f.timestamp_us = stamp;
                    observe(f);
                }
                return true;
            }
            bool ok = true;
            for (auto& f : frames) {
                if (!safety && (emergency || shutdown || lost))
                    return false;
                try {
                    ok &= transmit(f);
                } catch (const std::exception&) {
                    if (!safety)
                        throw;
                    ok = false; // Keep attempting safe outputs to the other devices.
                }
            }
            return ok;
        });
    }
    void require_free_slot(TxSlotClaim claim, uint64_t skip = 0) const {
        require(claim.length && claim.offset + claim.length <= 8, "Invalid TX slot");
        for (auto& [key, d] : drivers) {
            if (key == skip)
                continue;
            for (auto other : d->claimed_tx_slots())
                require(!slots_overlap(claim, other), "TX slot already bound");
            if (d->family_id() == "damiao") {
                auto m = std::static_pointer_cast<const DamiaoState>(d->snapshot());
                for (auto pending : m->pending_addresses)
                    require(!pending.claims(claim.can_id), "TX slot reserved by ID write");
            }
        }
    }
    template <class Operation> void device_command(uint64_t id, Operation op) {
        auto& driver = *drivers.at(id);
        require(s.channel_started && !s.config.listen_only && !lost, "CAN unavailable");
        auto bus = context();
        require(op(driver, bus), "Device rejected command");
        for (auto& [key, d] : drivers)
            if (key != id)
                d->restage_shared(bus);
        try {
            require(bus.flush(), "Device transmit failed");
        } catch (...) {
            // A rejected disable may already have cleared the driver's local
            // enable flag. Force safe outputs before releasing the transport.
            stop_all("发送失败已失能", true);
            teardown();
            throw;
        }
    }
    void stop_all(const char* reason, bool all) {
        DiagPauseGuard guard(*this);
        bool ok = true;
        for (auto& slot : s.slots)
            slot.active = false;
        if (s.mcu_scheduler) {
            try {
                control_scheduler(WISP_SCHED_STOP, 255);
                s.diag.sched_active_mask = 0;
            } catch (const std::exception&) {
                ok = false;
            }
        }
        auto bus = context(true);
        for (auto& [id, d] : drivers) {
            try {
                d->disarm(reason, all, bus);
            } catch (const std::exception&) {
                ok = false;
            }
        }
        try {
            if (s.channel_started)
                ok &= bus.flush();
        } catch (const std::exception&) {
            ok = false;
        }
        if (!ok) {
            // Do not leave a failed stop on a live channel with an active lease.
            if (upgrading())
                s.ota_phase = OtaPhase::Failed;
            teardown();
            throw std::runtime_error("Disconnected: scheduler or motor disable delivery failed");
        }
    }
    void teardown() {
        DiagPauseGuard guard(*this);
        ++safety_epoch;
        stop_reader();
        if (gs && handle->is_open() && s.channel_started) {
            try {
                gs->stop();
            } catch (const std::exception&) {
            }
        }
        if (socket_open) {
            socket->close();
            socket_open = false;
        }
        native.reset();
        s.is_wisp_native = s.clock_synced = false;
        s.clock_rms_us = s.clock_slope_ppm = 0;
        s.device_alias.clear();
        ext.reset();
        gs.reset();
        if (handle)
            handle->close();
        handle.reset();
        s.connected = s.channel_started = s.has_wisp_ext = s.mcu_scheduler = false;
        s.diag = {};
        s.diag.can_state = uint8_t(CanBusState::Stopped);
        last_sampled_mask = 0;
        s.slots = {};
        for (auto& [id, d] : drivers)
            d->on_disconnect();
        interval = Us::zero();
        resolution.update(false);
        control_tx = context();
        changed = true;
    }
    void disconnect() {
        DiagPauseGuard guard(*this);
        if (s.connected) {
            try {
                stop_all("断连已自动失能", false);
            } catch (const std::exception& e) {
                s.banner = e.what();
            }
            if (s.ota_phase == OtaPhase::Uploading && ext) {
                try {
                    ext->ota_abort();
                } catch (const std::exception&) {
                }
            }
        }
        if (upgrading())
            s.ota_phase = OtaPhase::Aborted;
        image.clear();
        teardown();
    }
    void control_scheduler(sched_action_t action, uint8_t mask) {
        if (native)
            native->control_slots(wispcan::SchedAction(action), mask);
        else
            ext->sched_ctrl(action, mask);
    }
    link_diag_t link_diag() {
        return native ? std::bit_cast<link_diag_t>(native->link_diag()) : ext->get_link_diag();
    }
    ota_info_response_t ota_info() {
        return native ? std::bit_cast<ota_info_response_t>(native->ota_info()) : ext->ota_info();
    }
    device_info_t device_info() {
        if (!native)
            return ext->get_device_info();
        auto d = native->device_info();
        device_info_t info{};
        require(device_info_set_uid(&info, d.uid.data(), d.uid.size()), "Invalid device UID");
        info.img_confirmed = d.img_confirmed;
        info.active_slot = d.active_slot;
        info.uptime_ms = d.uptime_ms;
        info.timestamp_us = d.timestamp_us;
        info.reset_count = d.reset_count;
        if (!d.alias.empty())
            device_info_set_alias(&info, d.alias.c_str());
        return info;
    }
    void sync_clock() {
        DiagPauseGuard guard(*this);
        require(bool(native), "Clock sync requires WispNative");
        auto est = native->sync_clock(8);
        s.clock_synced = est.has_lock();
        s.clock_rms_us = est.rms_error_us();
        s.clock_slope_ppm = est.slope_ppm();
    }
    void start_native(CanBitrateConfig cfg) {
        wispcan::BitrateConfig config{cfg.nominal_bitrate,
                                      cfg.data_bitrate,
                                      cfg.fd,
                                      cfg.listen_only,
                                      cfg.loopback,
                                      cfg.nominal_sample_point ? cfg.nominal_sample_point
                                                               : (cfg.fd ? .875 : .75),
                                      cfg.data_sample_point ? cfg.data_sample_point : .75};
        auto hz = s.capabilities.can_core_clk_hz;
        auto actual = [&](uint32_t& rate, double& point, double target, bool data) {
            auto t = wispcan::compute_timing(hz, rate, target, data);
            auto sample = 1 + t.prop_seg + t.phase_seg1;
            auto total = sample + t.phase_seg2;
            rate = hz / (total * t.brp);
            point = double(sample) / total;
        };
        native->configure(config);
        actual(s.config.nominal_bitrate, s.config.nominal_sample_point, config.nominal_sample_point, false);
        if (cfg.fd)
            actual(s.config.data_bitrate, s.config.data_sample_point, config.data_sample_point, true);
        sync_clock();
        using Mode = wispcan::CanMode;
        auto mode = Mode::TxFifoOrder | Mode::ErrEvents;
        if (cfg.fd)
            mode = mode | Mode::Fd;
        if (cfg.loopback)
            mode = mode | Mode::Loopback;
        if (cfg.listen_only)
            mode = mode | Mode::ListenOnly;
        native->start(mode);
    }
    SlotState slot_state(uint8_t i, uint8_t active_mask) {
        bool active = active_mask & (1 << i);
        if (native) {
            auto status = native->get_slot(i);
            auto f = from_sdk(status.cfg.frame);
            f.source = FrameSource::McuSlot;
            f.slot_index = i;
            return {{f, status.cfg.period_us}, active, status.tx_ok, status.tx_err};
        }
        auto status = ext->sched_get(i);
        return {{slot_frame(status.cfg), status.cfg.period_us}, active, status.tx_ok, status.tx_err};
    }
    void apply_slot(unsigned i, const SlotState& status) {
        auto& slot = s.slots[i];
        uint32_t delta = status.tx_ok - slot.tx_ok;
        if (status.tx_ok < slot.tx_ok && delta > 0x80000000u)
            delta = status.tx_ok;
        slot = status;
        // A reconnect establishes a baseline, not new transmissions.
        if (s.connected && (slot.active || delta || slot.tx_err)) {
            auto f = slot.cfg.frame;
            // Sampled completions have no echo. Advance the latest bus timestamp
            // by elapsed host time, retaining the reader's extended timestamp epoch.
            f.timestamp_us = bus_stamp + (now_us() - bus_sampled_at);
            observe(f, delta, status.cfg.period_us / 1000.);
        }
    }
    // A full refresh establishes all slot configurations. Background polls also
    // read a newly stopped slot once, to capture its final completion counters.
    DiagnosticSample collect_diagnostics(link_diag_t baseline, bool full) {
        DiagnosticSample result;
        result.diag = baseline;
        if (ext || native) {
            require(!ext || ext->is_open(), "Wisp Extension disconnected");
            if (s.mcu_scheduler || (s.capabilities.caps_flags & WISP_CAP_LINK_DIAG))
                result.diag = link_diag();
            if (s.mcu_scheduler) {
                auto mask = full ? 0xff : baseline.sched_active_mask | result.diag.sched_active_mask;
                for (unsigned i = 0; i < result.slots.size() && !emergency && !shutdown; ++i)
                    if (mask & (1u << i))
                        result.slots[i] = slot_state(i, result.diag.sched_active_mask);
            }
        } else if (gs && (gs->limits().base.feature & gs::State)) {
            auto st = gs->state();
            result.diag.can_state = st.state;
            result.diag.tx_err_cnt = st.txerr;
            result.diag.rx_err_cnt = st.rxerr;
        }
        return result;
    }
    void apply_diagnostics(const DiagnosticSample& result) {
        if (result.error)
            std::rethrow_exception(result.error);
        s.diag = result.diag;
        last_sampled_mask = s.diag.sched_active_mask;
        for (unsigned i = 0; i < result.slots.size(); ++i)
            if (result.slots[i])
                apply_slot(i, *result.slots[i]);
        changed = true;
    }
    void read_slots() { apply_diagnostics(collect_diagnostics(s.diag, true)); }
    void refresh_metadata() {
        if (!ext && !native)
            return;
        s.device_info = device_info();
        s.device_alias = s.device_info.has_alias ? s.device_info.alias.data : "";
        if (s.capabilities.caps_flags & WISP_CAP_FW_OTA)
            s.ota_info = ota_info();
    }
    // Only the owner can change the transport or issue explicit EP0 commands.
    // Wait for the borrowed transport, then invalidate any pre-command sample.
    struct DiagPauseGuard {
        Impl& p;
        explicit DiagPauseGuard(Impl& p) : p(p) {
            if (p.diag_pause_depth++ != 0)
                return;
            std::unique_lock lock(p.diag_ctrl_mu);
            p.diag_allowed = false;
            p.diag_cv.notify_all();
            p.diag_cv.wait(lock, [&] { return !p.diag_in_flight; });
            p.pending_diag.reset();
        }
        ~DiagPauseGuard() {
            if (--p.diag_pause_depth != 0)
                return;
            std::lock_guard lock(p.diag_ctrl_mu);
            p.diag_baseline = p.s.diag;
            p.diag_baseline.sched_active_mask = p.last_sampled_mask;
            p.diag_allowed = p.s.connected && !p.upgrading() && !p.shutdown &&
                             (p.native || p.ext || (p.gs && (p.gs->limits().base.feature & gs::State)));
            p.diag_cv.notify_all();
        }
    };
    void poll_diagnostics() {
        std::unique_lock lock(diag_ctrl_mu);
        auto due_at = Clock::now() + 500ms;
        while (!diag_stop) {
            diag_cv.wait(lock, [&] { return diag_stop || (diag_allowed && !pending_diag); });
            if (diag_stop)
                break;
            if (diag_cv.wait_until(lock, due_at, [&] { return diag_stop || !diag_allowed; }) || diag_stop)
                continue;
            diag_in_flight = true;
            auto baseline = diag_baseline;
            lock.unlock();
            DiagnosticSample sample;
            try {
                sample = collect_diagnostics(baseline, false);
            } catch (...) {
                sample.error = std::current_exception();
            }
            lock.lock();
            pending_diag = std::move(sample);
            due_at = Clock::now() + 500ms;
            diag_in_flight = false;
            diag_cv.notify_all();
            wake.notify_all();
        }
    }
    void drain_diagnostics() {
        std::optional<DiagnosticSample> sample;
        {
            std::lock_guard lock(diag_ctrl_mu);
            if (!pending_diag)
                return;
            sample = std::exchange(pending_diag, std::nullopt);
            diag_baseline = sample->diag;
            diag_cv.notify_all();
        }
        apply_diagnostics(*sample);
        if ((s.capabilities.caps_flags & WISP_CAP_LINK_DIAG) && s.channel_started && !s.diag.channel_started)
            throw std::runtime_error("CAN channel stopped");
    }
    void attach(const std::string& id, CanBitrateConfig cfg) {
        require(cfg.nominal_bitrate && (!cfg.fd || cfg.data_bitrate), "Invalid bitrate");
        auto list = enumerate();
        auto it = std::ranges::find(list, id, &AdapterDescriptor::id);
        require(it != list.end(), "Adapter not present");
        attach(*it, cfg);
    }
    void attach(const AdapterDescriptor& adapter, CanBitrateConfig cfg) {
        DiagPauseGuard guard(*this);
        const auto& id = adapter.id;
        s.adapter = adapter;
        s.config = cfg;
        s.capabilities = {};
        s.device_info = {};
        s.ota_info = {};
        candidates.clear();
        reset_frames();
        try {
            if (adapter.kind == BackendKind::UsbWispNative) {
                native = wispcan::WispDevice::open(id);
                s.is_wisp_native = true;
            } else if (adapter.kind == BackendKind::Slcan) {
                require(!cfg.fd || adapter.supports_fd, "SLCAN adapter does not support CAN FD");
                slcan_open = slcan && slcan->open(id, cfg);
                require(slcan_open, "Cannot open SLCAN adapter");
            } else if (adapter.kind == BackendKind::SocketCan) {
                socket_open = socket->open(id, cfg);
                require(socket_open, "Cannot open SocketCAN");
                if (adapter.has_wisp_ext)
                    ext = std::make_unique<WispExtClient>(adapter.vid, adapter.pid, adapter.serial,
                                                          adapter.wisp_ext_interface);
            } else {
#if CANOPY_HAS_VIRTUAL_BACKEND
                handle = (demos && demos->device(id) ? demos : usb)->open(id);
#else
                handle = usb->open(id);
#endif
                require(bool(handle), "Cannot claim USB adapter; check kernel driver or permissions");
                gs = std::make_unique<GsUsbClient>(handle);
                s.adapter.supports_fd = gs->limits().base.feature & gs::Fd;
                if (adapter.has_wisp_ext)
                    ext = std::make_unique<WispExtClient>(handle, adapter.wisp_ext_interface);
            }
            if (s.ota_phase == OtaPhase::Rebooting)
                require(ext || native, "Wisp Extension unavailable after reboot");
            if (ext || native) {
                s.capabilities =
                    native ? std::bit_cast<capabilities_t>(native->capabilities()) : ext->get_capabilities();
                s.has_wisp_ext = true;
                if (s.ota_phase == OtaPhase::Rebooting) {
                    auto info = device_info();
                    require(info.uid.length == upgrade_uid.size() &&
                                std::equal(upgrade_uid.begin(), upgrade_uid.end(), info.uid.data),
                            "Different device after reboot");
                }
                s.mcu_scheduler = s.capabilities.caps_flags & WISP_CAP_PERIODIC_TX;
                if (s.mcu_scheduler)
                    control_scheduler(WISP_SCHED_STOP, 255);
            }
            if (native)
                start_native(cfg);
            if (gs) {
                gs->start(cfg);
                s.config.nominal_bitrate = gs->actual_nominal_bitrate();
                s.config.nominal_sample_point = gs->actual_nominal_sample_point();
                if (cfg.fd) {
                    s.config.data_bitrate = gs->actual_data_bitrate();
                    s.config.data_sample_point = gs->actual_data_sample_point();
                }
            }
            s.channel_started = true;
            s.diag.channel_started = true;
            s.diag.can_state = 0;
            read_slots();
            refresh_metadata();
            bus_sampled_at = now_us();
            bus_stamp = native || (gs && (gs->limits().base.feature & gs::HwTimestamp))
                            ? s.device_info.timestamp_us
                            : bus_sampled_at;
            if ((native || ext) && (s.capabilities.caps_flags & WISP_CAP_LINK_DIAG))
                s.channel_started = s.diag.channel_started;
            for (auto& [id, d] : drivers) {
                d->configure_bus(cfg.fd);
                d->on_reconnect();
            }
            ++safety_epoch;
            s.connected = true;
            s.banner = "已连接";
            if (s.channel_started)
                start_reader();
        } catch (...) {
            teardown();
            throw;
        }
    }
    void slots(sched_action_t action, uint8_t mask) {
        DiagPauseGuard guard(*this);
        require(s.connected && action >= 0 && action <= 2, "Invalid scheduler action");
        if (action == WISP_SCHED_START) {
            require(s.channel_started && !s.config.listen_only && !lost && !emergency, "CAN unavailable");
            for (int i = 0; i < 8; ++i)
                if (mask & (1 << i)) {
                    const auto& c = s.slots[i].cfg;
                    if (!valid_period(c.period_us))
                        mask &= ~(1 << i);
                    else
                        require(!c.frame.fd || s.config.fd, "FD slot requires FD mode");
                }
            require(mask != 0, "No configured slots selected");
        }
        if (s.mcu_scheduler) {
            control_scheduler(action, mask);
            read_slots();
            return;
        }
        for (int i = 0; i < 8; ++i)
            if (mask & (1 << i)) {
                auto& slot = s.slots[i];
                if (action == WISP_SCHED_CLEAR)
                    slot = {};
                else if (action == WISP_SCHED_STOP)
                    slot.active = false;
                else if (!slot.active) {
                    slot.active = true;
                    due[i] = Clock::now() + Us(slot.cfg.period_us);
                }
            }
    }
    Clock::time_point schedule(Clock::time_point now) {
        auto next = now + 5ms;
        if (!s.mcu_scheduler && !emergency && !shutdown && !lost)
            for (int i = 0; i < 8; ++i) {
                auto& slot = s.slots[i];
                if (!slot.active)
                    continue;
                if (now >= due[i]) {
                    if (transmit(slot.cfg.frame))
                        ++slot.tx_ok;
                    else
                        ++slot.tx_err;
                    auto period = Us(slot.cfg.period_us);
                    due[i] = now + period - (now - due[i]) % period;
                    changed = true;
                }
                next = std::min(next, due[i]);
            }
        return next;
    }
    void begin(std::vector<uint8_t> bytes, bool perm, bool auto_stop) {
        DiagPauseGuard guard(*this);
        auto header = parse_mcuboot_image(bytes);
        require(bool(header), "Invalid MCUboot image");
        require((native || ext) && (s.capabilities.caps_flags & WISP_CAP_FW_OTA), "Firmware OTA unavailable");
        read_slots();
        refresh_metadata();
        require(s.ota_info.img_confirmed && !s.ota_info.reboot_pending, "Confirm the running image first");
        require(bytes.size() <= s.ota_info.max_image_bytes && s.ota_info.max_chunk_bytes >= 192,
                "Image or chunk exceeds device limits");
        if (s.channel_started || s.diag.channel_started || s.diag.sched_active_mask) {
            require(auto_stop, "WISP_CAN_ACTIVE");
            stop_all("升级已自动失能", false);
            interval = Us::zero();
            resolution.update(false);
            if (socket_open)
                require(socket->stop_channel(), "Cannot stop SocketCAN; bring the link down first");
            stop_reader();
            if (native)
                native->stop();
            if (gs)
                gs->stop();
            s.channel_started = false;
            s.diag = link_diag();
            require(!s.diag.channel_started && !s.diag.sched_active_mask, "WISP_CAN_ACTIVE");
        }
        require(!emergency && !shutdown && !cancel_upload, "OTA interrupted");
        require(s.device_info.uid.length == upgrade_uid.size(), "Missing device UID");
        std::copy_n(s.device_info.uid.data, upgrade_uid.size(), upgrade_uid.begin());
        if (!native)
            ext->ota_begin(bytes.size(), crc32_ieee(bytes));
        image = std::move(bytes);
        expected = header->ih_ver;
        permanent = perm;
        seq = 0;
        s.ota_written = 0;
        s.ota_total = image.size();
        s.ota_phase = OtaPhase::Uploading;
        s.banner = "固件传输中";
        if (ext) {
            try {
                s.ota_info = ota_info();
            } catch (...) {
                cancel_upload = true; // upload() must abort the transaction we just started.
                throw;
            }
        } else {
            // The native SDK starts the transaction inside ota_flash().
            s.ota_info.state = WISP_OTA_RECEIVING;
            s.ota_info.expected_size = image.size();
            s.ota_info.bytes_written = 0;
        }
    }
    void upload() {
        bool finished = false;
        if (native && !cancel_upload && !shutdown) {
            try {
                native->ota_flash(image, permanent, [&](wispcan::OtaProgress p) {
                    require(!cancel_upload && !shutdown && !emergency, "OTA interrupted");
                    s.ota_info.bytes_written = s.ota_written = p.bytes_written;
                    if (Clock::now() >= publish_at)
                        publish();
                });
                finished = true;
            } catch (...) {
                // The SDK aborts the device transaction when the callback throws.
                if (!cancel_upload && !shutdown && !emergency)
                    throw;
                cancel_upload = true;
            }
        }
        if (!finished && (cancel_upload || shutdown)) {
            DiagPauseGuard guard(*this);
            if (ext)
                ext->ota_abort();
            image.clear();
            refresh_metadata();
            s.ota_phase = OtaPhase::Aborted;
            s.banner = "升级已取消";
            return;
        }
        if (ext && s.ota_written < image.size()) {
            auto chunk =
                std::span(image).subspan(s.ota_written, std::min<size_t>(192, image.size() - s.ota_written));
            ext->ota_write(seq++, chunk);
            s.ota_written += chunk.size();
            s.ota_info.bytes_written = s.ota_written;
            return;
        }
        if (native)
            native->reboot();
        else {
            ext->ota_finish(permanent);
            ext->reboot();
        }
        image.clear();
        teardown();
        s.ota_phase = OtaPhase::Rebooting;
        s.banner = "等待设备重启";
        retry_at = Clock::now() + 150ms;
        deadline = retry_at + 20s;
    }
    void reconnect() {
        DiagPauseGuard guard(*this);
        auto previous = s.adapter;
        auto cfg = s.config;
        bool found = false;
        for (const auto& candidate : ota_candidates(previous, enumerate())) {
            if (expected_pid && candidate.pid != expected_pid)
                continue;
            try {
                attach(candidate, cfg);
                if (!s.ota_info.reboot_pending) {
                    found = true;
                    break;
                }
                teardown();
            } catch (const std::exception& e) {
                s.banner = e.what();
            }
        }
        if (!found) {
            s.adapter = previous;
            s.config = cfg;
            require(Clock::now() < deadline, "Firmware reconnect timed out");
            retry_at = Clock::now() + 100ms;
            return;
        }
        auto& c = s.capabilities;
        require(s.has_wisp_ext && same_version(expected, s.ota_info.slot0_ver) &&
                    c.fw_major == expected.major && c.fw_minor == expected.minor &&
                    c.fw_patch == uint8_t(expected.revision) && (permanent == s.ota_info.img_confirmed),
                "Firmware version or boot state mismatch");
        s.ota_phase = OtaPhase::Verified;
        s.banner = "固件版本已验证";
    }
    // RX is drained even between deadlines. A slower controller can accumulate
    // dt locally; all contributions to one bus cycle share a compositor.
    Clock::time_point control_cycle(Clock::time_point now) {
        uint32_t period = 0;
        if (s.channel_started && !emergency && !shutdown && !s.config.listen_only)
            for (auto& [id, d] : drivers)
                if (auto us = d->desired_tick_us(); us && (!period || us < period))
                    period = us;
        if (interval != Us(period)) {
            interval = Us(period);
            control_last_at = now;
            control_next_at = now + interval;
        }
        resolution.update((period && period <= 5000) ||
                          (!s.mcu_scheduler && std::ranges::any_of(s.slots, [](auto& slot) {
                              return slot.active && slot.cfg.period_us <= 5000;
                          })));
        receive();
        now = Clock::now();
        if (period && now >= control_next_at && !emergency && !lost) {
            double dt = std::clamp(std::chrono::duration<double>(now - control_last_at).count(), 1e-5, 0.05);
            for (auto& [id, d] : drivers)
                d->tick(dt, control_tx);
            if (!control_tx.flush() && !emergency && !shutdown)
                throw std::runtime_error("Control tick delivery failed");
            control_last_at = now;
            control_next_at += interval;
            auto finished = Clock::now();
            if (finished - control_next_at > 5 * interval)
                control_next_at = finished + interval;
            changed = true;
        }
        return period ? control_next_at : Clock::time_point::max();
    }
    void run() {
        std::unique_lock lock(owner);
        while (!shutdown) {
            if (!commands.empty()) {
                auto task = std::move(commands.front());
                commands.pop_front();
                task();
            }
            auto now = Clock::now();
            auto next = commands.empty() ? now + 10ms : now;
            try {
                if (s.ota_phase == OtaPhase::Uploading) {
                    upload();
                    changed = true;
                    if (s.ota_phase == OtaPhase::Uploading)
                        next = Clock::now();
                } else if (s.ota_phase == OtaPhase::Rebooting) {
                    if (now >= retry_at) {
                        reconnect();
                        changed = true;
                    }
                } else if (s.connected) {
                    if (lost || (handle && !handle->is_open())) {
                        disconnect();
                        s.banner = "连接已断开";
                    } else {
                        auto control_due = control_cycle(now);
                        sample(now);
                        next = schedule(now);
                        next = std::min(next, control_due);
                        drain_diagnostics();
                    }
                }
            } catch (const std::exception& e) {
                bool failed = upgrading();
                disconnect();
                if (failed)
                    s.ota_phase = OtaPhase::Failed;
                s.banner = e.what();
                changed = true;
            }
            if (changed && (now >= publish_at || upgrading()))
                publish();
            if (pending_notify && now >= notify_at) {
                pending_notify = false;
                notify_at = now + 20ms;
                auto cb = notify;
                if (cb) {
                    lock.unlock();
                    try {
                        cb();
                    } catch (...) {
                        lock.lock();
                        notify = {};
                        s.banner = "Notify callback failed";
                        changed = true;
                        continue;
                    }
                    lock.lock();
                }
            }
            if (changed)
                next = std::min(next, publish_at);
            if (!shutdown && commands.empty()) {
                if (waiting_commands.load(std::memory_order_relaxed)) {
                    // Release the non-fair Windows SRWLOCK so queued callers (e.g. E-Stop) are never starved.
                    lock.unlock();
                    std::this_thread::yield();
                    lock.lock();
                } else if (next > Clock::now()) {
                    wake.wait_until(lock, next);
                }
            }
        }
        disconnect();
        {
            std::lock_guard diag_lock(diag_ctrl_mu);
            diag_stop = true;
        }
        diag_cv.notify_all();
        if (diag_worker.joinable())
            diag_worker.join();
        for (auto& task : commands)
            task(); // release pending synchronous callers
        commands.clear();
        s.shutdown_complete = true;
        publish();
        drivers.clear();
    }
};
CanopySession::CanopySession(std::shared_ptr<IUsbTransport> u, std::shared_ptr<VirtualWispUsbDevice> d,
                             std::shared_ptr<ISocketCanBackend> sc, size_t cap,
                             std::shared_ptr<ISlcanBackend> slcan, DeviceRegistry reg)
    : impl_(std::make_unique<Impl>(std::move(u), std::move(d), std::move(sc), cap, std::move(slcan),
                                   std::move(reg))) {}
CanopySession::~CanopySession() { request_shutdown(); }
std::vector<AdapterDescriptor> CanopySession::enumerate_adapters() const { return impl_->enumerate(); }
std::shared_ptr<VirtualWispUsbDevice>
CanopySession::virtual_device([[maybe_unused]] const std::string& id) const {
#if CANOPY_HAS_VIRTUAL_BACKEND
    if (impl_->demos)
        return impl_->demos->device(id);
#endif
    return nullptr;
}
bool CanopySession::connect(const std::string& id, CanBitrateConfig cfg) {
    auto& p = *impl_;
    return p.command([&] {
        p.disconnect();
        p.s.ota_phase = OtaPhase::Idle;
        p.s.ota_written = p.s.ota_total = 0;
        p.attach(id, cfg);
    });
}
void CanopySession::disconnect() {
    auto& p = *impl_;
    p.cancel_upload = true;
    p.release_gates();
    p.command([&] { p.disconnect(); }, true);
}
void CanopySession::request_shutdown() {
    auto& p = *impl_;
    p.shutdown = true;
    p.release_gates();
    p.wake.notify_all();
    if (p.worker_id == std::this_thread::get_id())
        return;
    std::lock_guard lock(p.join_mutex);
    if (p.worker.joinable())
        p.worker.join();
}
const DeviceRegistry& CanopySession::device_registry() const noexcept { return impl_->registry; }
SessionSnapshot CanopySession::snapshot() const {
    auto& p = *impl_;
    std::unique_lock lock(p.publication);
    auto view = p.published;
    lock.unlock();
    return *view;
}
std::shared_ptr<const TelemetryStream> CanopySession::device_telemetry(uint64_t instance_id) const {
    std::unique_lock lock(impl_->publication);
    auto view = impl_->published;
    lock.unlock();
    auto it = std::ranges::find(view->devices, instance_id, &DeviceInstanceSnapshot::instance_id);
    return it == view->devices.end() ? nullptr : it->telemetry;
}
void CanopySession::set_notify_callback(std::function<void()> cb) {
    auto& p = *impl_;
    std::lock_guard lock(p.owner);
    p.notify = std::move(cb);
    p.pending_notify = true;
    p.wake.notify_all();
}
std::vector<CanFrame> CanopySession::trace(size_t n) const {
    auto& p = *impl_;
    std::lock_guard lock(p.trace_mutex);
    auto count = std::min<uint64_t>(n, p.s.trace_size);
    std::vector<CanFrame> result;
    result.reserve(count);
    for (auto i = p.s.trace_sequence - count; i < p.s.trace_sequence; ++i)
        result.push_back(p.history[i % p.capacity]);
    return result;
}
std::vector<CanFrame> CanopySession::trace_since(uint64_t after, const SessionSnapshot& through) const {
    auto& p = *impl_;
    std::lock_guard lock(p.trace_mutex);
    if (through.capture_epoch != p.s.capture_epoch || through.trace_sequence > p.s.trace_sequence)
        return {};
    const auto before_ring = p.s.trace_sequence - p.s.trace_size;
    after = std::max(after, before_ring);
    if (after >= through.trace_sequence)
        return {};
    std::vector<CanFrame> result;
    result.reserve(through.trace_sequence - after);
    for (auto i = after; i < through.trace_sequence; ++i)
        result.push_back(p.history[i % p.capacity]);
    return result;
}
void CanopySession::clear_frames() {
    impl_->command([&] { impl_->reset_frames(); });
}
bool CanopySession::send_frame(CanFrame f) {
    return impl_->command([&] { impl_->send(f); });
}
bool CanopySession::configure_slot(uint8_t i, SlotConfig cfg) {
    auto& p = *impl_;
    return p.command([&] {
        Impl::DiagPauseGuard guard(p);
        require(p.s.connected && i < 8 && valid_period(cfg.period_us) && valid_tx(cfg.frame) &&
                    (!cfg.frame.fd || p.s.config.fd),
                "Invalid slot");
        if (p.native && p.s.mcu_scheduler)
            p.native->configure_slot({i, to_sdk(cfg.frame), cfg.period_us});
        else if (p.s.mcu_scheduler)
            p.ext->sched_set(slot_request(i, cfg.frame, cfg.period_us));
        p.s.slots[i] = {cfg};
        if (p.s.mcu_scheduler)
            p.read_slots();
    });
}
bool CanopySession::control_slots(sched_action_t a, uint8_t mask) {
    return impl_->command([&] { impl_->slots(a, mask); });
}
bool CanopySession::refresh_scheduler() {
    return impl_->command([&] {
        Impl::DiagPauseGuard guard(*impl_);
        require(impl_->s.connected, "Disconnected");
        impl_->refresh_metadata();
        impl_->read_slots();
    });
}
uint64_t CanopySession::bind_device(std::string_view family_id, std::string name, std::any config) {
    auto& p = *impl_;
    uint64_t id{};
    p.command([&] {
        auto family = p.registry.find(family_id);
        require(family, "Unknown family");
        auto driver = family->create(std::move(name), config);
        require(driver && driver->family_id() == family_id, "Invalid device driver");
        driver->configure_bus(p.s.config.fd);
        if (!p.s.connected &&
            (family_id == "damiao" || family_id == "lingkong" || family_id == "robstride" ||
             family_id == "cybergear" || family_id == "cubemars"))
            driver->on_disconnect();
        if (family_id == "cubemars") {
            auto m = std::static_pointer_cast<const CubeMarsState>(driver->snapshot());
            require(cubemars_binding_error(p.s.devices, m->binding).empty(), "CubeMars ID conflict");
        }
        if (family_id == "robstride" || family_id == "cybergear") {
            auto m = std::static_pointer_cast<const RobStrideState>(driver->snapshot());
            require(robstride_binding_error(p.s.devices, m->binding).empty(), "RobStride ID conflict");
        }
        if (family_id == "lingkong") {
            auto m = std::static_pointer_cast<const LingKongState>(driver->snapshot());
            require(lingkong_binding_error(p.s.devices, m->binding).empty(), "LingKong ID conflict");
        }
        if (family_id == "damiao") {
            auto m = std::static_pointer_cast<const DamiaoState>(driver->snapshot());
            require(damiao_binding_error(p.s.devices, {m->tx_id, m->rx_id}).empty(), "Damiao ID conflict");
        }
        for (auto rx : driver->claimed_rx_ids())
            for (auto& [key, d] : p.drivers)
                require(!std::ranges::contains(d->claimed_rx_ids(), rx), "RX ID already bound");
        for (auto claim : driver->claimed_tx_slots())
            p.require_free_slot(claim);
        p.drivers.emplace(p.next_instance_id, std::move(driver));
        id = p.next_instance_id++;
    });
    return id;
}
uint64_t CanopySession::bind_discovery(const DiscoveryCandidate& c) {
    return bind_device(c.family_id, c.default_name, c.bind_config);
}
bool CanopySession::unbind_device(uint64_t id) {
    auto& p = *impl_;
    return p.command([&] {
        auto& driver = *p.drivers.at(id);
        if (driver.enabled())
            p.device_command(id, [](auto& d, auto& bus) {
                d.disarm("", true, bus);
                return true;
            });
        p.drivers.erase(id);
    });
}
bool CanopySession::set_device_enabled(uint64_t id, bool enabled) {
    return impl_->command(
        [&] { impl_->device_command(id, [&](auto& d, auto& bus) { return d.set_enabled(enabled, bus); }); });
}
bool CanopySession::send_device_command(uint64_t id, std::any cmd) {
    return impl_->command([&] {
        auto* dji = std::any_cast<DjiCommand>(&cmd);
        auto* drive = dji ? std::get_if<DjiDriveMode>(dji) : nullptr;
        if (drive) {
            auto& driver = *impl_->drivers.at(id);
            require(driver.family_id() == "dji_rm", "Invalid device");
            auto next = std::static_pointer_cast<const DjiState>(driver.snapshot())->config;
            require(next.model == DjiModel::GM6020, "Drive switching requires GM6020");
            if (next.drive != *drive) {
                next.drive = *drive;
                impl_->require_free_slot(dji_slot(next), id);
                // Flush the old shared frame before moving the claim, including on TX failure.
                if (driver.enabled())
                    impl_->device_command(id, [](auto& d, auto& bus) { return d.set_enabled(false, bus); });
            }
        }
        auto* dm = std::any_cast<DamiaoCommand>(&cmd);
        if (dm && std::holds_alternative<DamiaoWriteParams>(*dm)) {
            auto& driver = *impl_->drivers.at(id);
            require(driver.family_id() == "damiao", "Invalid device");
            auto m = std::static_pointer_cast<const DamiaoState>(driver.snapshot());
            DamiaoAddress address{m->tx_id, m->rx_id};
            for (auto [rid, raw] : std::get<DamiaoWriteParams>(*dm).entries) {
                if (rid == 7)
                    address.mst = raw;
                else if (rid == 8)
                    address.esc = raw;
                else
                    continue;
                require(damiao_binding_error(impl_->s.devices, address, id).empty(), "Damiao ID conflict");
            }
        }
        auto* cm_cmd = std::any_cast<CubeMarsCommand>(&cmd);
        if (cm_cmd) {
            auto& driver = *impl_->drivers.at(id);
            require(driver.family_id() == "cubemars", "Invalid device");
            if (auto wp = std::get_if<CubeMarsWriteParam>(cm_cmd); wp && wp->addr == 0x00) {
                auto next = std::static_pointer_cast<const CubeMarsState>(driver.snapshot())->binding;
                next.drive_id = uint8_t(wp->value);
                require(cubemars_binding_error(impl_->s.devices, next, id).empty(), "CubeMars ID conflict");
            }
            if (!impl_->s.connected && (std::holds_alternative<CubeMarsControlMode>(*cm_cmd) ||
                                        std::holds_alternative<CubeMarsConfig>(*cm_cmd))) {
                auto bus = impl_->context();
                require(driver.apply_command(cmd, bus), "Invalid preview");
                return;
            }
        }
        auto* rs = std::any_cast<RobStrideCommand>(&cmd);
        if (rs) {
            auto& driver = *impl_->drivers.at(id);
            require(driver.family_id() == "robstride" || driver.family_id() == "cybergear", "Invalid device");
            if (auto change = std::get_if<RobStrideSetCanId>(rs)) {
                auto next = std::static_pointer_cast<const RobStrideState>(driver.snapshot())->binding;
                next.motor_id = change->new_id;
                require(robstride_binding_error(impl_->s.devices, next, id).empty(), "RobStride ID conflict");
            }
            if (!impl_->s.connected && (std::holds_alternative<RobStrideControlMode>(*rs) ||
                                        std::holds_alternative<RobStrideConfig>(*rs))) {
                auto bus = impl_->context();
                require(driver.apply_command(cmd, bus), "Invalid preview");
                return;
            }
        }
        auto* lk = std::any_cast<LingKongCommand>(&cmd);
        bool preview = lk && (std::holds_alternative<LingKongControlMode>(*lk) ||
                              std::holds_alternative<LingKongConfig>(*lk));
        if (!impl_->s.connected && (preview || drive || (dm && std::holds_alternative<DamiaoSwitchMode>(*dm)))) {
            auto& driver = *impl_->drivers.at(id);
            auto bus = impl_->context();
            require((drive || driver.family_id() == (preview ? "lingkong" : "damiao")) &&
                        driver.apply_command(cmd, bus),
                    "Invalid preview");
            return;
        }
        impl_->device_command(id, [&](auto& d, auto& bus) { return d.apply_command(cmd, bus); });
    });
}
uint64_t CanopySession::bind_motor(std::string name, DeviceProfile profile, uint32_t tx, uint32_t rx) {
    return bind_device("damiao", std::move(name), DamiaoBindConfig{std::move(profile), tx, rx});
}
bool CanopySession::unbind_motor(uint64_t id) {
    return unbind_device(id);
}
bool CanopySession::set_motor_enabled(uint64_t id, bool enabled) {
    return set_device_enabled(id, enabled);
}
bool CanopySession::set_motor_zero(uint64_t id) {
    return send_device_command(id, DamiaoCommand{DamiaoSetZero{}});
}
bool CanopySession::set_motor_target(uint64_t id, MotorTarget target) {
    return send_device_command(id, DamiaoCommand{target});
}
bool CanopySession::trigger_estop() {
    auto& p = *impl_;
    p.emergency = true;
    ++p.safety_epoch;
    p.release_gates();
    p.wake.notify_all();
    bool result = p.command(
        [&] {
            ++p.safety_epoch;
            ++p.s.estop_count;
            p.s.banner = "急停：电机已失能，周期发送已停止";
            p.stop_all("急停已失能", true);
            p.receive(); // Publish queued completions with the stop transition.
        },
        true);
    p.emergency = false;
    return result;
}
bool CanopySession::set_device_alias(const std::string& alias) {
    auto& p = *impl_;
    return p.command([&] {
        Impl::DiagPauseGuard guard(p);
        require(p.s.has_wisp_ext && (p.s.capabilities.caps_flags & WISP_CAP_ALIAS_STORE),
                "Alias unavailable");
        if (p.native)
            p.native->set_alias(alias);
        else {
            device_control_request_t req{};
            require(alias.find('\0') == alias.npos &&
                        device_control_request_set_set_alias(&req, alias.c_str()),
                    "Alias must be at most 32 bytes");
            p.ext->device_control(req);
        }
        p.refresh_metadata();
        p.s.adapter.alias = p.s.device_alias;
        p.s.banner = "设备别名已保存";
    });
}
bool CanopySession::identify_device(uint16_t duration_ms) {
    auto& p = *impl_;
    return p.command([&] {
        Impl::DiagPauseGuard guard(p);
        require(p.s.has_wisp_ext, "Identify unavailable");
        if (p.native)
            p.native->identify(duration_ms);
        else {
            device_control_request_t req{};
            req.has_identify_ms = true;
            req.identify_ms = duration_ms;
            p.ext->device_control(req);
        }
        p.s.banner = duration_ms ? "已启动闪灯寻线" : "已停止闪灯寻线";
    });
}
bool CanopySession::sync_device_clock() {
    return impl_->command([&] { impl_->sync_clock(); });
}
bool CanopySession::start_ota(std::vector<uint8_t> bytes, bool perm, bool auto_stop) {
    return start_ota(std::move(bytes), perm, auto_stop, 0);
}
bool CanopySession::start_ota(std::vector<uint8_t> bytes, bool perm, bool auto_stop, uint16_t expected_pid) {
    auto& p = *impl_;
    return p.command([&] {
        p.expected_pid = expected_pid;
        p.cancel_upload = false;
        p.begin(std::move(bytes), perm, auto_stop);
    });
}
bool CanopySession::confirm_ota() {
    auto& p = *impl_;
    return p.command([&] {
        Impl::DiagPauseGuard guard(p);
        require(p.native || p.ext, "No Wisp Extension");
        if (p.native)
            p.native->ota_confirm();
        else
            p.ext->ota_confirm();
        p.refresh_metadata();
        require(p.s.ota_info.img_confirmed, "Confirmation failed");
        p.s.banner = "固件已确认";
    });
}
void CanopySession::abort_ota() {
    auto& p = *impl_;
    p.cancel_upload = true;
    p.release_gates();
    p.wake.notify_all();
}
} // namespace canopy
