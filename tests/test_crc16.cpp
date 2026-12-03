#include "bisr/rom/crc16.h"
#include "test_framework.h"

#include <array>
#include <cstdint>

using bisr::rom::crc16;

TEST_CASE("crc16: empty input returns init value") {
    CHECK_EQ(crc16({}), std::uint16_t{0xFFFF});
}

TEST_CASE("crc16: standard check value for '123456789' (CRC-16/MODBUS)") {
    const std::array<std::uint8_t, 9> data{'1', '2', '3', '4', '5', '6', '7', '8', '9'};
    CHECK_EQ(crc16(data), std::uint16_t{0x4B37});
}

TEST_CASE("crc16: custom init value is honoured") {
    const std::array<std::uint8_t, 1> data{0x00};
    CHECK(crc16(data, 0x0000) != crc16(data, 0xFFFF));
}
