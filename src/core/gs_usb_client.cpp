#include "gs_wire.h"
#include <algorithm>
#include <cmath>
#include <chrono>
#include <stdexcept>
namespace canopy {
namespace gs {
std::optional<Timing> calculate_bittiming(uint32_t clock, const timing_limits& l, uint32_t rate,
                                          bool data, double sample) {
    if (!rate || !clock || !l.brp_inc || !l.brp_min || l.brp_max > 65536 || !l.sjw_max || !l.tseg1_min ||
        !l.tseg2_min || l.tseg1_min > l.tseg1_max || l.tseg2_min > l.tseg2_max || l.tseg1_max > 65535 ||
        l.tseg2_max > 65535)
        return {};
    if (sample == 0.0)
        sample = data ? 0.75 : rate > 800000 ? 0.75 : rate > 500000 ? 0.8 : 0.875;
    else if (!(sample > 0.5 && sample <= 0.95))
        return {};
    std::optional<Timing> best;
    std::pair<double, double> score{0.05, 1.0};
    for (uint64_t brp = l.brp_min; brp <= l.brp_max; brp += l.brp_inc) {
        double ideal = double(clock) / rate / brp;
        if (ideal < 2)
            break;
        for (auto tq : {std::floor(ideal), std::ceil(ideal)}) {
            if (tq < 1 + l.tseg1_min + l.tseg2_min || tq > 1 + l.tseg1_max + l.tseg2_max)
                continue;
            auto b =
                std::clamp(std::round(tq * (1 - sample)), std::max(double(l.tseg2_min), tq - 1 - l.tseg1_max),
                           std::min(double(l.tseg2_max), tq - 1 - l.tseg1_min));
            auto actual = clock / (brp * tq);
            std::pair candidate{std::abs(actual / rate - 1), std::abs(1 - b / tq - sample)};
            if (candidate >= score)
                continue;
            uint32_t t1 = tq - 1 - b, t2 = b;
            best = Timing{{t1 / 2, t1 - t1 / 2, t2, std::min(l.sjw_max, t2), uint32_t(brp)},
                          uint32_t(std::lround(actual)), 1 - b / tq};
            score = candidate;
        }
    }
    return best;
}
size_t serialize_into(const gs_host_frame& h, std::span<uint8_t, 80> buffer) {
    const auto& f = h.frame;
    if (f.dlc > (f.fd ? 64 : 8))
        throw std::invalid_argument("Bad gs_usb frame length");
    auto bytes = buffer.first((f.fd ? 76 : 20) + (h.timestamped ? 4 : 0));
    std::ranges::fill(bytes, 0);
    auto p = bytes.data();
    le::put32(p, h.echo_id);
    le::put32(p + 4, f.id | (f.extended ? 0x80000000u : 0) | (f.rtr ? 0x40000000u : 0) |
                         (f.error ? 0x20000000u : 0));
    p[8] = can_len_to_dlc(f.dlc);
    p[10] = (f.fd ? 2 : 0) | (f.brs ? 4 : 0);
    if (!f.rtr)
        std::copy_n(f.data.begin(), f.dlc, p + 12);
    if (h.timestamped)
        le::put32(p + bytes.size() - 4, f.timestamp_us);
    return bytes.size();
}
std::vector<uint8_t> serialize(const gs_host_frame& h) {
    std::array<uint8_t, 80> bytes;
    auto size = serialize_into(h, bytes);
    return {bytes.begin(), bytes.begin() + size};
}
std::optional<gs_host_frame> deserialize(std::span<const uint8_t> bytes) {
    if (bytes.size() < 12 || bytes[9])
        return {};
    gs_host_frame h;
    auto& f = h.frame;
    auto p = bytes.data();
    f.fd = p[10] & 2;
    f.brs = p[10] & 4;
    size_t n = f.fd ? 76 : 20;
    h.timestamped = bytes.size() == n + 4;
    if ((bytes.size() != n && !h.timestamped) || p[8] > (f.fd ? 15 : 8))
        return {};
    f.dlc = can_dlc_to_len(p[8]);
    h.echo_id = le::u32(p);
    auto id = le::u32(p + 4);
    f.id = id & 0x1fffffff;
    f.extended = id >> 31;
    f.rtr = id & 0x40000000;
    f.error = id & 0x20000000;
    if (!f.error && !valid_tx(f))
        return {};
    f.source = h.echo_id != rx_echo ? FrameSource::HostTx : f.error ? FrameSource::Error : FrameSource::Rx;
    std::copy_n(p + 12, f.dlc, f.data.begin());
    if (h.timestamped)
        f.timestamp_us = le::u32(p + n);
    return h;
}
} // namespace gs
namespace {
template <class T> T transfer(IUsbDeviceHandle& h, gs::Request op, std::optional<T> value = {}) {
    auto bytes = gs::encode(value.value_or(T{}));
    int rc = h.control_transfer(value ? 0x41 : 0xc1, op, 0, 0, bytes.data(), bytes.size(), 500);
    if (rc != int(bytes.size()))
        throw std::runtime_error("gs_usb request " + std::to_string(op) + " failed: " + std::to_string(rc));
    return gs::decode<T>(bytes.data());
}
} // namespace
GsUsbClient::GsUsbClient(std::shared_ptr<IUsbDeviceHandle> h) : handle_(std::move(h)) {
    if (!handle_)
        throw std::invalid_argument("Missing gs_usb handle");
    transfer<uint32_t>(*handle_, gs::HostFormat, 0xbeef);
    config_ = transfer<gs::gs_device_config>(*handle_, gs::DeviceConfig);
    limits_.base = transfer<gs::gs_device_bt_const>(*handle_, gs::BtConst);
    if (limits_.base.feature & gs::ExtendedTiming)
        limits_ = transfer<gs::gs_device_bt_const_extended>(*handle_, gs::BtConstExt);
    else
        limits_.data = limits_.base.nominal;
}
void GsUsbClient::start(CanBitrateConfig c) {
    auto& b = limits_.base;
    uint32_t flags = (c.fd ? unsigned(gs::Fd) : 0) | (c.listen_only ? 1 : 0) | (c.loopback ? 2 : 0) |
                     (b.feature & gs::HwTimestamp);
    double nominal_sp = c.nominal_sample_point > 0 ? c.nominal_sample_point : c.fd ? 0.875 : 0.0;
    auto n = gs::calculate_bittiming(b.fclk_can, b.nominal, c.nominal_bitrate, false, nominal_sp);
    auto d = gs::calculate_bittiming(b.fclk_can, limits_.data, c.data_bitrate, true,
                                     c.data_sample_point > 0 ? c.data_sample_point : 0.75);
    if ((flags & ~b.feature) || !n || (c.fd && !d))
        throw std::invalid_argument("Unsupported CAN mode or timing");
    stop();
    transfer<gs::gs_device_bittiming>(*handle_, gs::BitTiming, n->wire);
    if (c.fd)
        transfer<gs::gs_device_bittiming>(*handle_, gs::DataBitTiming, d->wire);
    transfer<gs::gs_device_mode>(*handle_, gs::Mode, gs::gs_device_mode{1, flags});
    flags_ = flags;
    actual_nominal_ = n->actual_bitrate;
    actual_data_ = c.fd ? d->actual_bitrate : 0;
    actual_nominal_sp_ = n->actual_sample_point;
    actual_data_sp_ = c.fd ? d->actual_sample_point : 0;
    running_ = true;
}
void GsUsbClient::stop() {
    running_ = false;
    for (auto& echo : pending_)
        echo.id = gs::rx_echo;
    transfer<gs::gs_device_mode>(*handle_, gs::Mode, gs::gs_device_mode{});
}
uint32_t GsUsbClient::timestamp() { return transfer<uint32_t>(*handle_, gs::Timestamp); }
gs::gs_device_state GsUsbClient::state() { return transfer<gs::gs_device_state>(*handle_, gs::GetState); }
void GsUsbClient::identify(bool on) { transfer<uint32_t>(*handle_, gs::Identify, on); }
int GsUsbClient::send(const CanFrame& f, uint32_t timeout) {
    if (!running_ || !valid_tx(f) || (flags_ & gs::ListenOnly) || (f.fd && !(flags_ & gs::Fd)))
        return IoError;
    uint32_t echo;
    {
        std::lock_guard lock(mutex_);
        if (next_echo_ == gs::rx_echo)
            next_echo_ = 0;
        echo = next_echo_++;
        // A lost completion must not exhaust the echo table indefinitely.
        auto& entry = pending_[echo % pending_.size()];
        entry.id = echo;
        auto& sent = entry.frame;
        sent = f;
        sent.source = FrameSource::HostTx;
        sent.slot_index = -1;
        std::fill(sent.data.begin() + (f.rtr ? 0 : f.dlc), sent.data.end(), 0);
        sent.dlc = can_dlc_to_len(can_len_to_dlc(f.dlc));
    }
    std::array<uint8_t, 80> bytes;
    auto length = gs::serialize_into({f, echo}, bytes);
    int rc = handle_->bulk_out(handle_->out_endpoint(), bytes.data(), length, timeout);
    if (rc == int(length))
        return rc;
    std::lock_guard lock(mutex_);
    auto& entry = pending_[echo % pending_.size()];
    if (entry.id == echo)
        entry.id = gs::rx_echo;
    return rc < 0 ? rc : int(IoError);
}
int GsUsbClient::receive(CanFrame& f, uint32_t timeout) {
    uint8_t bytes[80];
    int rc = handle_->bulk_in(handle_->in_endpoint(), bytes, sizeof bytes, timeout);
    if (rc <= 0)
        return rc;
    if (rc > int(sizeof bytes))
        return IoError;
    auto h = gs::deserialize({bytes, size_t(rc)});
    if (!h)
        return IoError;
    f = h->frame;
    if (f.source == FrameSource::HostTx) {
        // CANnectivity only preserves the echo ID, channel and flags.
        std::lock_guard lock(mutex_);
        if (auto& p = pending_[h->echo_id % pending_.size()]; p.id == h->echo_id) {
            f = p.frame;
            f.timestamp_us = h->frame.timestamp_us;
            p.id = gs::rx_echo;
        }
    }
    if (h->timestamped) {
        if (f.timestamp_us + 0x80000000ull < uint32_t(last_stamp_))
            last_stamp_ += 1ull << 32;
        last_stamp_ = (last_stamp_ & ~0xffffffffull) | f.timestamp_us;
        f.timestamp_us = last_stamp_;
    } else
        f.timestamp_us = std::chrono::duration_cast<std::chrono::microseconds>(
                             std::chrono::steady_clock::now().time_since_epoch())
                             .count();
    return rc;
}
} // namespace canopy
