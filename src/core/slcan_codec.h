#pragma once
#include "canopy/can_types.h"
#include <astrial/serial/types.hpp>
#include <algorithm>
#include <charconv>
#include <cctype>
#include <format>
#include <optional>
#include <stdexcept>
#include <string_view>

namespace canopy {
inline std::string slcan_nominal_cmd(uint32_t rate) {
    constexpr uint32_t rates[]{10000, 20000, 50000, 100000, 125000, 250000, 500000, 800000, 1000000};
    for (unsigned i = 0; i < std::size(rates); ++i)
        if (rate == rates[i])
            return std::format("S{}\r", i);
    throw std::invalid_argument(std::format("Unsupported SLCAN nominal bitrate: {} bit/s", rate));
}
inline std::string slcan_data_cmd(uint32_t rate) {
    for (unsigned n : {1u, 2u, 4u, 5u, 8u})
        if (rate == n * 1000000)
            return std::format("Y{}\r", n);
    throw std::invalid_argument(std::format("Unsupported SLCAN data bitrate: {} bit/s", rate));
}
inline bool encode_slcan_frame(const CanFrame& f, std::string& line) {
    if (!valid_tx(f))
        return {};
    const char type = f.rtr ? 'r' : !f.fd ? 't' : f.brs ? 'b' : 'd';
    auto dlc = can_len_to_dlc(f.dlc);
    line.clear();
    std::format_to(std::back_inserter(line), "{}{:0{}X}{:X}", f.extended ? char(std::toupper(type)) : type,
                   f.id, f.extended ? 8 : 3, dlc);
    if (!f.rtr) {
        constexpr char hex[] = "0123456789ABCDEF";
        for (unsigned i = 0; i < can_dlc_to_len(dlc); ++i) {
            auto byte = i < f.dlc ? f.data[i] : 0;
            line += hex[byte >> 4];
            line += hex[byte & 15];
        }
    }
    line += '\r';
    return true;
}
inline std::optional<std::string> encode_slcan_frame(const CanFrame& f) {
    std::string line;
    if (!encode_slcan_frame(f, line))
        return {};
    return line;
}
inline std::optional<CanFrame> decode_slcan_line(std::string_view line) {
    constexpr std::string_view types = "tTrRdDbB";
    if (line.empty() || types.find(line.front()) == types.npos)
        return {};
    auto type = line.front();
    line.remove_prefix(1);
    auto hex = [&](unsigned width, unsigned& value) {
        if (line.size() < width)
            return false;
        auto end = line.data() + width;
        auto [ptr, ec] = std::from_chars(line.data(), end, value, 16);
        line.remove_prefix(width);
        return ec == std::errc{} && ptr == end;
    };
    CanFrame f{};
    f.extended = type >= 'A' && type <= 'Z';
    f.rtr = type == 'r' || type == 'R';
    f.brs = type == 'b' || type == 'B';
    f.fd = f.brs || type == 'd' || type == 'D';
    unsigned id, dlc;
    if (!hex(f.extended ? 8 : 3, id) || !hex(1, dlc))
        return {};
    f.id = id;
    f.dlc = can_dlc_to_len(dlc);
    if (!valid_tx(f))
        return {};
    for (unsigned i = 0; !f.rtr && i < f.dlc; ++i) {
        unsigned byte;
        if (!hex(2, byte))
            return {};
        f.data[i] = static_cast<uint8_t>(byte);
    }
    unsigned timestamp;
    if (!line.empty() && !(line.size() == 4 && hex(4, timestamp)))
        return {};
    return f;
}
inline std::optional<AdapterDescriptor> classify_slcan_port(const astrial::SerialInfo& info) {
    auto text = info.description + "\n" + info.manufacturer;
    std::ranges::transform(text, text.begin(), [](unsigned char c) { return char(std::tolower(c)); });
    auto matches = [&](std::string_view token) { return text.find(token) != text.npos; };
    auto usb = [&](uint16_t vid, uint16_t pid) { return info.vendor_id == vid && info.product_id == pid; };
    if (info.port_name.empty() || usb(0x0d28, 0x0204) || matches("daplink") || matches("cmsis") ||
        matches("st-link") || matches("j-link"))
        return {};
    std::string name;
    bool fd = false;
    if (usb(0x16d0, 0x117e)) {
        name = "CANable 2.0";
        fd = true;
    } else if (usb(0xad50, 0x60c4))
        name = "CANable";
    else if (usb(0x04d8, 0x0a0b))
        name = "USBtin";
    else if (usb(0x1d50, 0x606f))
        name = "CANable slcan";
    else if (matches("canable2")) {
        name = "CANable 2.0";
        fd = true;
    } else if (matches("canable") || matches("slcan") || matches("cantact") || matches("usbtin"))
        name = info.description.empty() ? info.manufacturer : info.description;
    else
        return {};
    return AdapterDescriptor{"slcan://" + info.port_name, name + " (" + info.port_name + ")",
                             BackendKind::Slcan, info.vendor_id, info.product_id, info.serial_number, false, fd};
}
} // namespace canopy
