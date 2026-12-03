#include "bisr/rom/crc16.h"

namespace bisr::rom {

std::uint16_t crc16(std::span<const std::uint8_t> data, std::uint16_t init) {
    std::uint16_t crc = init;
    for (std::uint8_t byte : data) {
        crc = static_cast<std::uint16_t>(crc ^ byte);
        for (int bit = 0; bit < 8; ++bit) {
            if (crc & 1u) {
                crc = static_cast<std::uint16_t>((crc >> 1) ^ 0xA001u);
            } else {
                crc = static_cast<std::uint16_t>(crc >> 1);
            }
        }
    }
    return crc;
}

} // namespace bisr::rom
