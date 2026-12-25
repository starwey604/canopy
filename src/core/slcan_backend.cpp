#include "canopy/slcan_backend.h"
#include "slcan_codec.h"
#include <astrial/serial/serial.hpp>
#include <condition_variable>
#include "bounded_queue.h"
#include <thread>
#include <utility>

namespace canopy {
using namespace std::chrono_literals;
namespace {
struct Receiver {
    std::mutex mutex;
    std::condition_variable ready;
    BoundedQueue<CanFrame, 4096> frames;
    uint64_t drops{};
    bool disconnected{}, discard_line{};
    std::string line;

    Receiver() { line.reserve(142); }
    void consume(std::span<const uint8_t> bytes) {
        std::lock_guard lock(mutex);
        if (disconnected)
            return;
        for (auto c : bytes) {
            if (c == '\r' || c == '\n' || c == '\a') {
                if (!discard_line && c != '\a') {
                    if (auto f = decode_slcan_line(line)) {
                        f->timestamp_us = std::chrono::duration_cast<std::chrono::microseconds>(
                            std::chrono::steady_clock::now().time_since_epoch()).count();
                        if (!frames.full())
                            frames.append() = *f;
                        else
                            ++drops;
                    }
                }
                line.clear();
                discard_line = false;
            } else if (line.size() < 142) { // B + 8 ID + DLC + 128 payload + 4 timestamp
                line += char(c);
            } else {
                discard_line = true;
            }
        }
        if (!frames.empty())
            ready.notify_all();
    }
    void disconnect() {
        std::lock_guard lock(mutex);
        disconnected = true;
        ready.notify_all();
    }
};
}
struct SlcanBackend::Connection {
    astrial::Serial serial;
    CanBitrateConfig cfg;
    std::shared_ptr<Receiver> rx = std::make_shared<Receiver>();

    std::string tx_line{};
    auto write(std::string_view line) {
        return serial.write({reinterpret_cast<const uint8_t*>(line.data()), line.size()}, 200ms);
    }
};
SlcanBackend::~SlcanBackend() { close(); }
std::vector<AdapterDescriptor> SlcanBackend::enumerate() {
    std::vector<AdapterDescriptor> ports;
    for (const auto& info : astrial::Serial::list_ports())
        if (auto d = classify_slcan_port(info))
            ports.push_back(std::move(*d));
    return ports;
}
bool SlcanBackend::open(const std::string& id, CanBitrateConfig cfg) {
    constexpr std::string_view prefix = "slcan://";
    if (!id.starts_with(prefix) || id.size() == prefix.size())
        throw std::invalid_argument("Expected slcan:// followed by a serial port");
    if (cfg.loopback)
        throw std::invalid_argument("SLCAN does not support loopback");
    auto nominal = slcan_nominal_cmd(cfg.nominal_bitrate);
    auto data = cfg.fd ? slcan_data_cmd(cfg.data_bitrate) : "";
    std::lock_guard lock(mutex_);
    close_locked();
    auto serial = astrial::Serial::builder().baud_rate(115200).auto_reconnect(false).open(id.substr(prefix.size()));
    if (!serial)
        throw std::system_error(serial.error(), id);
    auto conn = std::make_shared<Connection>(std::move(*serial), cfg);
    conn->tx_line.reserve(142);
    conn->serial.on_disconnect([rx = conn->rx](const auto&) { rx->disconnect(); });
    conn->serial.on_data([rx = conn->rx](auto bytes) { rx->consume(bytes); });
    auto command = [&](std::string_view line) {
        if (auto result = conn->write(line); !result)
            throw std::system_error(result.error(), "SLCAN configuration write");
    };
    command("C\r");
    std::this_thread::sleep_for(10ms);
    command(nominal);
    if (cfg.fd)
        command(data);
    command(cfg.listen_only ? "L\r" : "O\r");
    connection_ = std::move(conn);
    return true;
}
void SlcanBackend::close_locked() {
    if (auto conn = std::exchange(connection_, {})) {
        conn->rx->disconnect();
        if (conn->serial.is_open())
            (void)conn->write("C\r");
        conn->serial.close();
    }
}
void SlcanBackend::close() {
    std::lock_guard lock(mutex_);
    close_locked();
}
bool SlcanBackend::is_open() const {
    std::lock_guard lock(mutex_);
    return connection_ && connection_->serial.is_open();
}
int SlcanBackend::send(const CanFrame& f) {
    std::lock_guard lock(mutex_);
    if (!connection_ || !connection_->serial.is_open())
        return Disconnected;
    auto& line = connection_->tx_line;
    if (!encode_slcan_frame(f, line) || connection_->cfg.listen_only || (f.fd && !connection_->cfg.fd))
        return IoError;
    if (auto result = connection_->write(line); !result) {
        if (result.error() == astrial::SerialError::WriteTimeout)
            return Timeout;
        return connection_->serial.is_open() ? IoError : Disconnected;
    }
    return 1;
}
int SlcanBackend::receive(CanFrame& f, uint32_t timeout_ms) {
    std::shared_ptr<Receiver> rx;
    {
        std::lock_guard lock(mutex_);
        if (!connection_)
            return Disconnected;
        rx = connection_->rx;
    }
    std::unique_lock lock(rx->mutex);
    if (!rx->ready.wait_for(lock, std::chrono::milliseconds(timeout_ms),
                            [&] { return rx->disconnected || !rx->frames.empty(); }))
        return Timeout;
    if (rx->disconnected)
        return Disconnected;
    f = rx->frames.front();
    rx->frames.pop_front();
    return 1;
}
uint64_t SlcanBackend::take_rx_drops() {
    std::lock_guard lock(mutex_);
    if (!connection_)
        return 0;
    std::lock_guard rx_lock(connection_->rx->mutex);
    return std::exchange(connection_->rx->drops, 0);
}
} // namespace canopy
