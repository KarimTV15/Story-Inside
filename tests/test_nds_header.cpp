// All fixtures here are synthetic: built byte-by-byte in the test.
// No ROM data and no Nintendo logo bitmap is used.
#include "bisr/rom/nds_header.h"
#include "test_framework.h"

#include <array>
#include <cstdint>
#include <cstring>
#include <string_view>

using namespace bisr::rom;

namespace {

using HeaderBytes = std::array<std::uint8_t, kNdsHeaderSize>;

void put_u32(HeaderBytes& h, std::size_t off, std::uint32_t v) {
    for (int i = 0; i < 4; ++i) {
        h[off + static_cast<std::size_t>(i)] = static_cast<std::uint8_t>(v >> (8 * i));
    }
}

void put_str(HeaderBytes& h, std::size_t off, std::string_view s) {
    std::memcpy(h.data() + off, s.data(), s.size());
}

HeaderBytes make_synthetic_header() {
    HeaderBytes h{};
    put_str(h, 0x000, "BISRTEST");
    put_str(h, 0x00C, "ZZZE");
    put_str(h, 0x010, "00");
    h[0x014] = 7; // 16 MiB
    h[0x01E] = 2; // rom version
    put_u32(h, 0x020, 0x4000);
    put_u32(h, 0x024, 0x02000800);
    put_u32(h, 0x028, 0x02000000);
    put_u32(h, 0x02C, 0x1000);
    put_u32(h, 0x030, 0x8000);
    put_u32(h, 0x034, 0x02380000);
    put_u32(h, 0x038, 0x02380000);
    put_u32(h, 0x03C, 0x800);
    put_u32(h, 0x040, 0x9000);
    put_u32(h, 0x044, 0x100);
    put_u32(h, 0x048, 0x9200);
    put_u32(h, 0x04C, 0x80);
    put_u32(h, 0x050, 0x5000);
    put_u32(h, 0x054, 0x40);
    put_u32(h, 0x068, 0xA000);
    put_u32(h, 0x080, 0x10000);
    put_u32(h, 0x084, 0x4000);
    write_nds_header_crcs(h);
    return h;
}

} // namespace

TEST_CASE("nds_header: rejects input smaller than header") {
    const std::array<std::uint8_t, 16> tiny{};
    const auto r = parse_nds_header(tiny);
    CHECK(!r);
    CHECK(r.error.has_value() && *r.error == NdsParseError::TooSmall);
}

TEST_CASE("nds_header: parses identification fields") {
    const auto h = make_synthetic_header();
    const auto r = parse_nds_header(h);
    CHECK(static_cast<bool>(r));
    CHECK(r.header->title == "BISRTEST");
    CHECK(r.header->game_code == "ZZZE");
    CHECK(r.header->maker_code == "00");
    CHECK_EQ(r.header->rom_version, std::uint8_t{2});
    CHECK(r.header->revision_string() == "ZZZE rev 2");
    CHECK_EQ(r.header->device_capacity_bytes(), std::uint64_t{16} * 1024 * 1024);
}

TEST_CASE("nds_header: parses ARM9/ARM7 sections and tables") {
    const auto h = make_synthetic_header();
    const auto r = parse_nds_header(h);
    CHECK_EQ(r.header->arm9.rom_offset, 0x4000u);
    CHECK_EQ(r.header->arm9.entry_address, 0x02000800u);
    CHECK_EQ(r.header->arm9.ram_address, 0x02000000u);
    CHECK_EQ(r.header->arm9.size, 0x1000u);
    CHECK_EQ(r.header->arm7.rom_offset, 0x8000u);
    CHECK_EQ(r.header->arm7.size, 0x800u);
    CHECK_EQ(r.header->fnt.offset, 0x9000u);
    CHECK_EQ(r.header->fat.size, 0x80u);
    CHECK_EQ(r.header->arm9_overlays.offset, 0x5000u);
    CHECK_EQ(r.header->arm9_overlays.size, 0x40u);
    CHECK_EQ(r.header->icon_title_offset, 0xA000u);
    CHECK_EQ(r.header->total_used_rom_size, 0x10000u);
}

TEST_CASE("nds_header: valid header CRC is detected") {
    const auto h = make_synthetic_header();
    CHECK(parse_nds_header(h).header->header_crc_valid);
}

TEST_CASE("nds_header: corrupted byte invalidates header CRC") {
    auto h = make_synthetic_header();
    h[0x00C] ^= 0xFF;
    CHECK(!parse_nds_header(h).header->header_crc_valid);
}

TEST_CASE("nds_header: synthetic zero logo does not match retail logo CRC") {
    const auto h = make_synthetic_header();
    CHECK(!parse_nds_header(h).header->logo_crc_matches_expected);
}

TEST_CASE("nds_header: non-printable title bytes are sanitised") {
    auto h = make_synthetic_header();
    h[0x000] = 0x01;
    write_nds_header_crcs(h);
    CHECK(parse_nds_header(h).header->title[0] == '?');
}

TEST_CASE("nds_header: accepts buffers larger than the header") {
    std::array<std::uint8_t, kNdsHeaderSize * 2> big{};
    const auto h = make_synthetic_header();
    std::memcpy(big.data(), h.data(), h.size());
    const auto r = parse_nds_header(big);
    CHECK(static_cast<bool>(r));
    CHECK(r.header->header_crc_valid);
}
