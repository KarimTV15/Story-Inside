#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

namespace bisr::rom {

// CRC-16 as used by the Nintendo DS cartridge header
// (reflected polynomial 0xA001, initial value 0xFFFF; a.k.a. CRC-16/MODBUS).
std::uint16_t crc16(std::span<const std::uint8_t> data, std::uint16_t init = 0xFFFF);

} // namespace bisr::rom
