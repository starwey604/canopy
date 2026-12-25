#pragma once
#include <array>
#include <cstdint>
#include <string>

namespace canopy {
enum class FrameSource { Rx, HostTx, McuSlot, Error };
struct CanFrame {
    uint32_t id{};
    bool extended{}, fd{}, brs{}, rtr{}, error{};
    uint8_t dlc{}; // bytes, not the encoded four-bit DLC
    std::array<uint8_t, 64> data{};
    uint64_t timestamp_us{};
    FrameSource source{FrameSource::Rx};
    int8_t slot_index{-1};
};
constexpr uint8_t can_dlc_to_len(unsigned dlc) {
    constexpr uint8_t lengths[]{0, 1, 2, 3, 4, 5, 6, 7, 8, 12, 16, 20, 24, 32, 48, 64};
    return dlc < 16 ? lengths[dlc] : 0;
}
constexpr uint8_t can_len_to_dlc(unsigned len) {
    for (uint8_t i = 0; i < 15; ++i)
        if (can_dlc_to_len(i) >= len)
            return i;
    return 15;
}
constexpr bool valid_tx(const CanFrame& f) {
    return !f.error && f.id <= (f.extended ? 0x1fffffffu : 0x7ffu) &&
           (f.fd ? !f.rtr && f.dlc <= 64 : !f.brs && f.dlc <= 8);
}
struct CanBitrateConfig {
    uint32_t nominal_bitrate{1000000}, data_bitrate{5000000};
    bool fd{}, listen_only{}, loopback{};
    double nominal_sample_point{}; // 0 = auto (FD: 0.875, Classic: bitrate-dependent)
    double data_sample_point{};    // 0 = auto (0.75)
};
enum class CanBusState : uint8_t { ErrorActive, ErrorWarning, ErrorPassive, BusOff, Stopped };
enum class BackendKind {
    VirtualWispCanFd,
    VirtualGenericGsUsb,
    UsbGsUsb,
    SocketCan,
    UsbWispNative,
    Slcan,
    LibusbGsUsb = UsbGsUsb
};
struct AdapterDescriptor {
    std::string id, display_name;
    BackendKind kind{};
    uint16_t vid{}, pid{};
    std::string serial;
    bool has_wisp_ext{}, supports_fd{};
    uint8_t wisp_ext_interface{1}, in_endpoint{}, out_endpoint{};
    std::string alias{};
};
} // namespace canopy
