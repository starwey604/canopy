#include "canopy/session.h"
#include "canopy/gs_usb.h"
#include "canopy/wisp_ext_client.h"
#include "canopy/ota_image.h"
#include "slot_wire.h"
#include "ota_reconnect.h"
#include <wispcan/device.hpp>
#include <bit>

#include <algorithm>
#include <atomic>
#include <chrono>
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
bool same_version(image_version_t a, image_version_t b) {
    return a.major == b.major && a.minor == b.minor && a.revision == b.revision && a.build_num == b.build_num;
}
} // namespace

// The owner lock serializes transitions and TX. Bulk reads never take it;
// publication and trace access never wait for a control transfer.
struct CanopySession::Impl {
    std::shared_ptr<IUsbTransport> usb;
    std::shared_ptr<VirtualUsbTransport> demos;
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
    std::atomic_bool shutdown{}, cancel_upload{}, emergency{}, lost{};
    std::atomic_uint64_t drops{}, safety_epoch{};
    std::jthread reader;
    std::deque<CanFrame> incoming, history;
    size_t capacity;
    SessionSnapshot s;
    std::shared_ptr<const SessionSnapshot> published;
    std::function<void()> notify;
    bool changed{}, pending_notify{};
    std::map<FrameKey, size_t> index;
    std::map<uint64_t, DamiaoMitCodec> codecs;
    uint64_t next_motor{1};
    uint64_t bus_stamp{}, bus_sampled_at{};
    std::array<Clock::time_point, 8> due{};
    Clock::time_point diag_at{}, sample_start{}, publish_at{}, notify_at{};
    double busy_seconds{}, rx{}, tx{};
    std::vector<uint8_t> image;
    image_version_t expected{};
    std::array<uint8_t, 12> upgrade_uid{};
    bool permanent{};
    uint16_t expected_pid{};
    uint32_t seq{};
    Clock::time_point retry_at{}, deadline{};
    std::jthread worker;

    Impl(std::shared_ptr<IUsbTransport> u, std::shared_ptr<VirtualWispUsbDevice> demo,
         std::shared_ptr<ISocketCanBackend> sock, size_t cap, std::shared_ptr<ISlcanBackend> serial)
        : usb(u ? u : std::make_shared<AstrialUsbTransport>()),
          demos(std::dynamic_pointer_cast<VirtualUsbTransport>(usb)),
          socket(sock ? sock : std::make_shared<SocketCanBackend>()),
          slcan(serial ? std::move(serial) : u ? nullptr : std::make_shared<SlcanBackend>()),
          injected_usb(bool(u)), capacity(cap) {
        if (!demos)
            demos =
                demo ? std::make_shared<VirtualUsbTransport>(demo) : std::make_shared<VirtualUsbTransport>();
        publish();
        worker = std::jthread([this] { run(); });
        worker_id = worker.get_id();
    }
    std::vector<AdapterDescriptor> enumerate() const {
        auto list = demos->enumerate();
        auto append = [&](auto other) { list.insert(list.end(), other.begin(), other.end()); };
        if (usb != demos)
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
        for (auto id : {"virtual://wispcan-fd", "virtual://generic-gsusb"})
            if (auto d = demos->device(id))
                d->gate().release_all();
    }
    void publish() {
        auto copy = std::make_shared<const SessionSnapshot>(s);
        {
            std::lock_guard lock(publication);
            copy.swap(published);
        }
        changed = false;
        pending_notify = true;
        publish_at = Clock::now() + 16ms;
    }
    bool upgrading() const {
        return s.ota_phase == OtaPhase::Uploading || s.ota_phase == OtaPhase::Rebooting;
    }
    template <class F> bool command(F fn, bool maintenance = false) {
        // A call queued behind a stop or a reconnect belongs to the old bus.
        auto epoch = safety_epoch.load();
        if (!maintenance && emergency)
            return false;
        std::lock_guard lock(owner);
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
        wake.notify_all();
        return ok;
    }
    void reset_frames() {
        {
            std::lock_guard lock(rx_mutex);
            incoming.clear();
        }
        {
            std::lock_guard lock(trace_mutex);
            history.clear();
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
            s.rows.emplace_back();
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
            if (looks_like_damiao_feedback(f)) {
                uint8_t id = f.data[0] & 15;
                if (std::ranges::none_of(s.discovered_devices,
                                         [&](auto& d) { return d.master_id == f.id && d.motor_id == id; }))
                    s.discovered_devices.push_back({f.id, id});
                row.decoded_summary = "Damiao #" + std::to_string(id);
            } else
                row.decoded_summary.clear();
            for (auto& m : s.motors)
                if (m.rx_id == f.id) {
                    if (auto t = codecs.at(m.instance_id).decode_feedback(f)) {
                        m.telemetry = t;
                        row.decoded_summary = m.name + " " + std::to_string(t->pos) + " rad";
                    }
                }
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
            if (history.size() == capacity)
                history.pop_front();
            history.push_back(f);
            ++s.trace_sequence;
            s.trace_size = history.size();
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
        reader = std::jthread([this](std::stop_token stop) {
            if (native) {
                uint64_t overflows = 0;
                try {
                    while (!stop.stop_requested()) {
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
            while (!stop.stop_requested()) {
                CanFrame f;
                int rc = gs         ? gs->receive(f, 50)
                         : slcan_open ? slcan->receive(f, 50)
                                      : socket->receive(f, 50);
                if (stop.stop_requested())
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
            reader.request_stop();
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
        std::deque<CanFrame> batch;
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
    void stop_all(const char* reason, bool all) {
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
        for (auto& m : s.motors) {
            bool disable = all || m.enabled;
            if (m.enabled)
                m.disarmed_reason = reason;
            m.enabled = false;
            m.target = {};
            if (disable && s.channel_started) {
                try {
                    if (!transmit(codecs.at(m.instance_id).special(m.tx_id, MotorAction::Disable)))
                        ok = false;
                } catch (const std::exception&) {
                    ok = false;
                }
            }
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
        s.slots = {};
        for (auto& m : s.motors) {
            if (m.enabled)
                m.disarmed_reason = "断连已自动失能";
            m.enabled = false;
            m.target = {};
            m.telemetry.reset();
        }
        changed = true;
    }
    void disconnect() {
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
    SlotState slot_state(uint8_t i) {
        bool active = s.diag.sched_active_mask & (1 << i);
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
    void read_slots() {
        if (!s.mcu_scheduler)
            return;
        s.diag = link_diag();
        for (int i = 0; i < 8; ++i) {
            if (emergency || shutdown)
                return;
            auto status = slot_state(i);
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
        changed = true;
    }
    void diagnostics() {
        if (ext || native) {
            if (s.mcu_scheduler)
                read_slots();
            else if (s.capabilities.caps_flags & WISP_CAP_LINK_DIAG)
                s.diag = link_diag();
            if (emergency || shutdown)
                return;
            s.device_info = device_info();
            s.device_alias = s.device_info.has_alias ? s.device_info.alias.data : "";
            if (s.capabilities.caps_flags & WISP_CAP_FW_OTA)
                s.ota_info = ota_info();
        } else if (gs && (gs->limits().base.feature & gs::State)) {
            auto st = gs->state();
            s.diag.can_state = st.state;
            s.diag.tx_err_cnt = st.txerr;
            s.diag.rx_err_cnt = st.rxerr;
        }
        diag_at = Clock::now() + 500ms;
        changed = true;
    }
    void attach(const std::string& id, CanBitrateConfig cfg) {
        require(cfg.nominal_bitrate && (!cfg.fd || cfg.data_bitrate), "Invalid bitrate");
        auto list = enumerate();
        auto it = std::ranges::find(list, id, &AdapterDescriptor::id);
        require(it != list.end(), "Adapter not present");
        attach(*it, cfg);
    }
    void attach(const AdapterDescriptor& adapter, CanBitrateConfig cfg) {
        const auto& id = adapter.id;
        s.adapter = adapter;
        s.config = cfg;
        s.capabilities = {};
        s.device_info = {};
        s.ota_info = {};
        s.discovered_devices.clear();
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
                handle = (demos->device(id) ? demos : usb)->open(id);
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
            diagnostics();
            bus_sampled_at = now_us();
            bus_stamp = native || (gs && (gs->limits().base.feature & gs::HwTimestamp))
                            ? s.device_info.timestamp_us
                            : bus_sampled_at;
            if ((native || ext) && (s.capabilities.caps_flags & WISP_CAP_LINK_DIAG))
                s.channel_started = s.diag.channel_started;
            for (auto& m : s.motors) {
                m.enabled = false;
                if (!m.disarmed_reason.empty())
                    m.disarmed_reason = "重连已自动失能，需手动重新使能";
                m.target = {};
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
    MotorInstance& motor(uint64_t id) {
        auto it = std::ranges::find(s.motors, id, &MotorInstance::instance_id);
        require(it != s.motors.end(), "Unknown motor");
        return *it;
    }
    void slots(sched_action_t action, uint8_t mask) {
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
        if (!s.mcu_scheduler)
            for (int i = 0; i < 8; ++i) {
                auto& slot = s.slots[i];
                if (!slot.active)
                    continue;
                if (now >= due[i] && !emergency && !shutdown && !lost) {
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
        auto header = parse_mcuboot_image(bytes);
        require(bool(header), "Invalid MCUboot image");
        require((native || ext) && (s.capabilities.caps_flags & WISP_CAP_FW_OTA), "Firmware OTA unavailable");
        diagnostics();
        require(s.ota_info.img_confirmed && !s.ota_info.reboot_pending, "Confirm the running image first");
        require(bytes.size() <= s.ota_info.max_image_bytes && s.ota_info.max_chunk_bytes >= 192,
                "Image or chunk exceeds device limits");
        if (s.channel_started || s.diag.channel_started || s.diag.sched_active_mask) {
            require(auto_stop, "WISP_CAN_ACTIVE");
            stop_all("升级已自动失能", false);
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
        s.ota_info.state = WISP_OTA_RECEIVING;
        s.ota_info.expected_size = image.size();
        s.ota_info.bytes_written = 0;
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
            if (ext)
                ext->ota_abort();
            image.clear();
            s.ota_info = ota_info();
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
    void run() {
        std::unique_lock lock(owner);
        while (!shutdown) {
            auto now = Clock::now();
            auto next = now + 10ms;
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
                    if (lost || (handle && !handle->is_open()) || (ext && !ext->is_open())) {
                        disconnect();
                        s.banner = "连接已断开";
                    } else {
                        receive();
                        sample(now);
                        next = schedule(now);
                        if (now >= diag_at && !emergency) {
                            diagnostics();
                            if ((native || ext) && (s.capabilities.caps_flags & WISP_CAP_LINK_DIAG) &&
                                s.channel_started && !s.diag.channel_started)
                                throw std::runtime_error("CAN channel stopped");
                        }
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
            if (!shutdown)
                wake.wait_until(lock, next);
        }
        disconnect();
        s.shutdown_complete = true;
        publish();
    }
};
CanopySession::CanopySession(std::shared_ptr<IUsbTransport> u, std::shared_ptr<VirtualWispUsbDevice> d,
                             std::shared_ptr<ISocketCanBackend> sc, size_t cap,
                             std::shared_ptr<ISlcanBackend> slcan)
    : impl_(std::make_unique<Impl>(std::move(u), std::move(d), std::move(sc), cap, std::move(slcan))) {}
CanopySession::~CanopySession() { request_shutdown(); }
std::vector<AdapterDescriptor> CanopySession::enumerate_adapters() const { return impl_->enumerate(); }
std::shared_ptr<VirtualWispUsbDevice> CanopySession::virtual_device(const std::string& id) const {
    return impl_->demos->device(id);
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
SessionSnapshot CanopySession::snapshot() const {
    auto& p = *impl_;
    std::unique_lock lock(p.publication);
    auto view = p.published;
    lock.unlock();
    return *view;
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
    return {p.history.end() - std::min(n, p.history.size()), p.history.end()};
}
std::vector<CanFrame> CanopySession::trace_since(uint64_t after, const SessionSnapshot& through) const {
    auto& p = *impl_;
    std::lock_guard lock(p.trace_mutex);
    if (through.capture_epoch != p.s.capture_epoch || through.trace_sequence > p.s.trace_sequence)
        return {};
    const auto before_ring = p.s.trace_sequence - p.history.size();
    after = std::max(after, before_ring);
    if (after >= through.trace_sequence)
        return {};
    return {p.history.begin() + (after - before_ring),
            p.history.begin() + (through.trace_sequence - before_ring)};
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
        require(impl_->s.connected, "Disconnected");
        impl_->read_slots();
    });
}
uint64_t CanopySession::bind_motor(std::string name, DeviceProfile profile, uint32_t tx, uint32_t rx) {
    auto& p = *impl_;
    uint64_t id = 0;
    p.command([&] {
        require(!name.empty() && tx <= 0x7ff && rx <= 0x7ff && tx != rx, "Invalid motor binding");
        for (auto& m : p.s.motors)
            require(m.tx_id != tx, "Motor already bound");
        auto key = p.next_motor++;
        p.codecs.try_emplace(key, profile);
        p.s.motors.push_back({key, std::move(name), std::move(profile), tx, rx, false, {}, {}, {}});
        id = key;
    });
    return id;
}
bool CanopySession::unbind_motor(uint64_t id) {
    auto& p = *impl_;
    return p.command([&] {
        auto& m = p.motor(id);
        if (m.enabled)
            p.send(p.codecs.at(id).special(m.tx_id, MotorAction::Disable));
        std::erase_if(p.s.motors, [&](auto& motor) { return motor.instance_id == id; });
        p.codecs.erase(id);
    });
}
bool CanopySession::set_motor_enabled(uint64_t id, bool enabled) {
    auto& p = *impl_;
    return p.command([&] {
        auto& m = p.motor(id);
        p.send(p.codecs.at(id).special(m.tx_id, enabled ? MotorAction::Enable : MotorAction::Disable));
        m.enabled = enabled;
        m.disarmed_reason.clear();
        m.target = {};
    });
}
bool CanopySession::set_motor_zero(uint64_t id) {
    auto& p = *impl_;
    return p.command([&] {
        auto& m = p.motor(id);
        p.send(p.codecs.at(id).special(m.tx_id, MotorAction::SetZero));
        m.target = {};
    });
}
bool CanopySession::set_motor_target(uint64_t id, MotorTarget target) {
    auto& p = *impl_;
    return p.command([&] {
        auto& m = p.motor(id);
        require(m.enabled, "Motor disarmed");
        auto& codec = p.codecs.at(id);
        auto clamped = codec.clamp(target);
        p.send(codec.encode_command(m.tx_id, clamped));
        m.target = clamped;
    });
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
        },
        true);
    p.emergency = false;
    return result;
}
bool CanopySession::set_device_alias(const std::string& alias) {
    auto& p = *impl_;
    return p.command([&] {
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
        p.s.device_info = p.device_info();
        p.s.adapter.alias = p.s.device_alias = p.s.device_info.has_alias ? p.s.device_info.alias.data : "";
        p.s.banner = "设备别名已保存";
    });
}
bool CanopySession::identify_device(uint16_t duration_ms) {
    auto& p = *impl_;
    return p.command([&] {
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
        require(p.native || p.ext, "No Wisp Extension");
        if (p.native)
            p.native->ota_confirm();
        else
            p.ext->ota_confirm();
        p.diagnostics();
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
