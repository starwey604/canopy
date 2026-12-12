#include "canopy/ota_image.h"
#include "little_endian.h"
#include <stdexcept>

namespace canopy {
uint32_t crc32_ieee(std::span<const uint8_t> bytes) {
    uint32_t crc = ~0u;
    for (auto b : bytes) {
        crc ^= b;
        for (int i = 0; i < 8; ++i)
            crc = (crc >> 1) ^ ((crc & 1) ? 0xedb88320u : 0);
    }
    return ~crc;
}
std::optional<ImageHeader> parse_mcuboot_header(std::span<const uint8_t> bytes, size_t total) {
    auto p = bytes.data();
    if (bytes.size() < 32 || bytes.size() > total || total > max_image_size || le::u32(p) != mcuboot_magic)
        return {};
    auto header = le::u16(p + 8);
    auto body = le::u32(p + 12);
    if (header < 32 || !body || uint64_t(header) + body > total)
        return {};
    return ImageHeader{header, body, {p[20], p[21], le::u16(p + 22), le::u32(p + 24)}};
}
std::vector<uint8_t> build_synthetic_mcuboot_image(uint8_t major, uint8_t minor, uint16_t revision,
                                                   uint32_t build_num, size_t total) {
    if (total <= 32 || total > max_image_size)
        throw std::invalid_argument("Invalid MCUboot image size");
    std::vector<uint8_t> image(total);
    auto p = image.data();
    le::put32(p, mcuboot_magic);
    le::put16(p + 8, 32);
    le::put32(p + 12, total - 32);
    p[20] = major;
    p[21] = minor;
    le::put16(p + 22, revision);
    le::put32(p + 24, build_num);
    for (size_t i = 32; i < total; ++i)
        p[i] = uint8_t(i * 37 + major);
    return image;
}
} // namespace canopy
