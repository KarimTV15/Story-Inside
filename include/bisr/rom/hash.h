#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>

namespace bisr::rom {

// Incremental SHA-1 (FIPS 180-4). Used only to identify the user's ROM dump.
class Sha1 {
public:
    Sha1();
    void update(std::span<const std::uint8_t> data);
    std::array<std::uint8_t, 20> finish();

private:
    void block(const std::uint8_t* p);
    std::array<std::uint32_t, 5> h_;
    std::array<std::uint8_t, 64> buf_{};
    std::size_t buf_len_ = 0;
    std::uint64_t total_ = 0;
};

// Incremental SHA-256 (FIPS 180-4).
class Sha256 {
public:
    Sha256();
    void update(std::span<const std::uint8_t> data);
    std::array<std::uint8_t, 32> finish();

private:
    void block(const std::uint8_t* p);
    std::array<std::uint32_t, 8> h_;
    std::array<std::uint8_t, 64> buf_{};
    std::size_t buf_len_ = 0;
    std::uint64_t total_ = 0;
};

// Incremental CRC-32 (IEEE 802.3, as used by zip and ROM databases).
class Crc32 {
public:
    void update(std::span<const std::uint8_t> data);
    std::uint32_t value() const { return ~crc_; }

private:
    std::uint32_t crc_ = 0xFFFFFFFFu;
};

std::string to_hex(std::span<const std::uint8_t> bytes);

} // namespace bisr::rom
