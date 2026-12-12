#include "canopy/socketcan_backend.h"
#include "canopy/version.h"
#ifdef __linux__
#include <linux/can/raw.h>
#include <linux/can/error.h>
#include <net/if.h>
#include <sys/eventfd.h>
#include <sys/socket.h>
#include <sys/ioctl.h>
#include <unistd.h>
#include <poll.h>
#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <utility>
namespace canopy {
struct SocketCanBackend::Socket {
    int fd = socket(PF_CAN, SOCK_RAW | SOCK_NONBLOCK | SOCK_CLOEXEC, CAN_RAW);
    int wake = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
    CanBitrateConfig cfg;
    ~Socket() {
        if (fd >= 0)
            ::close(fd);
        if (wake >= 0)
            ::close(wake);
    }
};
std::vector<AdapterDescriptor> SocketCanBackend::enumerate() {
    namespace fs = std::filesystem;
    std::vector<AdapterDescriptor> list;
    std::error_code ec;
    for (auto it = fs::directory_iterator("/sys/class/net", ec); !ec && it != fs::directory_iterator();
         it.increment(ec)) {
        auto path = it->path();
        auto name = path.filename().string();
        if (!name.starts_with("can") && !name.starts_with("vcan"))
            continue;
        AdapterDescriptor d{};
        d.id = "socketcan://" + name;
        d.display_name = name;
        d.kind = BackendKind::SocketCan;
        unsigned mtu{};
        std::ifstream(path / "mtu") >> mtu;
        d.supports_fd = mtu == CANFD_MTU;
        auto usb = path / "device" / "..";
        std::ifstream(usb / "idVendor") >> std::hex >> d.vid;
        std::ifstream(usb / "idProduct") >> std::hex >> d.pid;
        std::ifstream(usb / "serial") >> d.serial;
        // Never direct EP0 traffic to an ambiguous second adapter.
        if (d.vid == wisp_usb_vid && d.pid == wisp_usb_pid && !d.serial.empty()) {
            std::error_code err;
            auto root = fs::canonical(usb, err);
            if (!err) {
                auto ctrl = root / (root.filename().string() + ":1.1");
                int cls{}, sub{}, proto{};
                std::ifstream(ctrl / "bInterfaceClass") >> std::hex >> cls;
                std::ifstream(ctrl / "bInterfaceSubClass") >> std::hex >> sub;
                std::ifstream(ctrl / "bInterfaceProtocol") >> std::hex >> proto;
                d.has_wisp_ext = cls == 255 && sub == 0x57 && proto == 0x43;
            }
        }
        list.push_back(d);
    }
    return list;
}
bool SocketCanBackend::open(const std::string& id, CanBitrateConfig cfg) {
    close();
    auto s = std::make_shared<Socket>();
    s->cfg = cfg;
    if (s->fd < 0 || s->wake < 0)
        return false;
    int one = 1;
    if (cfg.fd && setsockopt(s->fd, SOL_CAN_RAW, CAN_RAW_FD_FRAMES, &one, sizeof one))
        return false;
    if (setsockopt(s->fd, SOL_CAN_RAW, CAN_RAW_RECV_OWN_MSGS, &one, sizeof one))
        return false;
    can_err_mask_t mask = CAN_ERR_MASK;
    if (setsockopt(s->fd, SOL_CAN_RAW, CAN_RAW_ERR_FILTER, &mask, sizeof mask))
        return false;
    sockaddr_can addr{};
    addr.can_family = AF_CAN;
    auto name = id.starts_with("socketcan://") ? id.substr(12) : id;
    addr.can_ifindex = if_nametoindex(name.c_str());
    if (!addr.can_ifindex || bind(s->fd, reinterpret_cast<sockaddr*>(&addr), sizeof addr))
        return false;
    std::lock_guard lock(mutex_);
    socket_ = s;
    return true;
}
bool SocketCanBackend::stop_channel() {
    std::lock_guard lock(mutex_);
    if (!socket_)
        return false;
    sockaddr_can addr{};
    socklen_t len = sizeof addr;
    if (getsockname(socket_->fd, reinterpret_cast<sockaddr*>(&addr), &len))
        return false;
    ifreq req{};
    if (!if_indextoname(addr.can_ifindex, req.ifr_name) || ioctl(socket_->fd, SIOCGIFFLAGS, &req))
        return false;
    req.ifr_flags &= ~IFF_UP;
    return ioctl(socket_->fd, SIOCSIFFLAGS, &req) == 0;
}
void SocketCanBackend::close() {
    std::lock_guard lock(mutex_);
    if (auto s = std::exchange(socket_, {}))
        eventfd_write(s->wake, 1);
}
int SocketCanBackend::send(const CanFrame& f) {
    std::lock_guard lock(mutex_);
    auto s = socket_;
    if (!s)
        return Disconnected;
    if (!valid_tx(f) || s->cfg.listen_only || (f.fd && !s->cfg.fd))
        return IoError;
    canfd_frame wire{};
    wire.can_id = f.id | (f.extended ? CAN_EFF_FLAG : 0) | (f.rtr ? CAN_RTR_FLAG : 0);
    wire.len = f.dlc;
    if (f.brs)
        wire.flags = CANFD_BRS;
    std::copy_n(f.data.begin(), f.dlc, wire.data);
    int n = f.fd ? CANFD_MTU : CAN_MTU;
    return write(s->fd, &wire, n) == n ? n : int(IoError);
}
int SocketCanBackend::receive(CanFrame& f, uint32_t timeout) {
    std::unique_lock lock(mutex_);
    auto s = socket_;
    lock.unlock();
    if (!s)
        return Disconnected;
    pollfd fds[] = {{s->fd, POLLIN, 0}, {s->wake, POLLIN, 0}};
    int rc = poll(fds, 2, timeout);
    if (!rc || (rc < 0 && errno == EINTR))
        return Timeout;
    if (fds[1].revents)
        return Cancelled;
    if (rc < 0 || !(fds[0].revents & POLLIN))
        return Disconnected;
    // Linux guarantees the same ID, length and data offsets for both MTUs.
    canfd_frame wire{};
    iovec buf{&wire, sizeof wire};
    msghdr msg{};
    msg.msg_iov = &buf;
    msg.msg_iovlen = 1;
    int n = recvmsg(s->fd, &msg, 0);
    if (n != CAN_MTU && n != CANFD_MTU)
        return IoError;
    f = {};
    f.id = wire.can_id & CAN_EFF_MASK;
    f.extended = wire.can_id & CAN_EFF_FLAG;
    f.rtr = wire.can_id & CAN_RTR_FLAG;
    f.error = wire.can_id & CAN_ERR_FLAG;
    f.fd = n == CANFD_MTU;
    f.brs = f.fd && (wire.flags & CANFD_BRS);
    f.dlc = wire.len;
    if (f.dlc > (f.fd ? 64 : 8))
        return IoError;
    std::copy_n(wire.data, f.dlc, f.data.begin());
    f.source = f.error                         ? FrameSource::Error
               : (msg.msg_flags & MSG_CONFIRM) ? FrameSource::HostTx
                                               : FrameSource::Rx;
    f.timestamp_us = std::chrono::duration_cast<std::chrono::microseconds>(
                         std::chrono::steady_clock::now().time_since_epoch())
                         .count();
    return n;
}
#else
namespace canopy {
std::vector<AdapterDescriptor> SocketCanBackend::enumerate() { return {}; }
bool SocketCanBackend::open(const std::string&, CanBitrateConfig) { return false; }
void SocketCanBackend::close() {}
bool SocketCanBackend::stop_channel() { return false; }
int SocketCanBackend::send(const CanFrame&) { return Disconnected; }
int SocketCanBackend::receive(CanFrame&, uint32_t) { return Disconnected; }
#endif
SocketCanBackend::~SocketCanBackend() { close(); }
}
