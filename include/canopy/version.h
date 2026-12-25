#pragma once

#include <cstdint>
#include <string_view>

namespace canopy {

inline constexpr std::string_view version = "0.1.0";
inline constexpr std::uint16_t wisp_usb_vid = 0x2fe3;
inline constexpr std::uint16_t wisp_usb_pid = 0x0002;
inline constexpr std::uint16_t wisp_native_pid = 0x0003;
inline constexpr std::uint8_t gs_usb_interface = 0;
inline constexpr std::uint8_t wisp_ctrl_interface = 1;

std::string_view wirelink_version() noexcept;

} // namespace canopy
