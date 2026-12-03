#include "bisr/rom/nds_header.h"

#include "bisr/rom/crc16.h"

namespace bisr::rom {
namespace {

std::uint16_t read_u16(std::span<const std::uint8_t> d, std::size_t off) {
    return static_cast<std::uint16_t>(d[off] | (d[off + 1] << 8));
}

std::uint32_t read_u32(std::span<const std::uint8_t> d, std::size_t off) {
    return static_cast<std::uint32_t>(d[off]) | (static_cast<std::uint32_t>(d[off + 1]) << 8) |
           (static_cast<std::uint32_t>(d[off + 2]) << 16) |
           (static_cast<std::uint32_t>(d[off + 3]) << 24);
}

std::string read_ascii(std::span<const std::uint8_t> d, std::size_t off, std::size_t len) {
    std::string s;
    s.reserve(len);
    for (std::size_t i = 0; i < len; ++i) {
        const auto c = static_cast<char>(d[off + i]);
        if (c == '\0') {
            break;
        }
        s.push_back((c >= 0x20 && c < 0x7F) ? c : '?');
    }
    return s;
}

NdsBinarySection read_section(std::span<const std::uint8_t> d, std::size_t off) {
    return {read_u32(d, off), read_u32(d, off + 4), read_u32(d, off + 8), read_u32(d, off + 12)};
}

NdsTable read_table(std::span<const std::uint8_t> d, std::size_t off) {
    return {read_u32(d, off), read_u32(d, off + 4)};
}

} // namespace

std::uint64_t NdsHeader::device_capacity_bytes() const {
    if (device_capacity > 15) {
        return 0;
    }
    return std::uint64_t{128 * 1024} << device_capacity;
}

std::string NdsHeader::revision_string() const {
    return game_code + " rev " + std::to_string(rom_version);
}

NdsParseResult parse_nds_header(std::span<const std::uint8_t> data) {
    NdsParseResult result;
    if (data.size() < kNdsHeaderSize) {
        result.error = NdsParseError::TooSmall;
        return result;
    }

    NdsHeader h;
    h.title = read_ascii(data, 0x000, 12);
    h.game_code = read_ascii(data, 0x00C, 4);
    h.maker_code = read_ascii(data, 0x010, 2);
    h.unit_code = data[0x012];
    h.device_capacity = data[0x014];
    h.rom_version = data[0x01E];

    h.arm9 = read_section(data, 0x020);
    h.arm7 = read_section(data, 0x030);
    h.fnt = read_table(data, 0x040);
    h.fat = read_table(data, 0x048);
    h.arm9_overlays = read_table(data, 0x050);
    h.arm7_overlays = read_table(data, 0x058);

    h.icon_title_offset = read_u32(data, 0x068);
    h.total_used_rom_size = read_u32(data, 0x080);
    h.header_size = read_u32(data, 0x084);

    h.logo_crc = read_u16(data, 0x15C);
    h.header_crc = read_u16(data, 0x15E);

    h.header_crc_valid = crc16(data.first(kNdsHeaderCrcRegionEnd)) == h.header_crc;
    h.logo_crc_matches_expected = h.logo_crc == kNdsExpectedLogoCrc;

    result.header = std::move(h);
    return result;
}

void write_nds_header_crcs(std::span<std::uint8_t, kNdsHeaderSize> header) {
    const std::uint16_t logo = crc16(std::span<const std::uint8_t>(header).subspan(kNdsLogoOffset, kNdsLogoSize));
    header[0x15C] = static_cast<std::uint8_t>(logo & 0xFF);
    header[0x15D] = static_cast<std::uint8_t>(logo >> 8);
    const std::uint16_t hdr = crc16(std::span<const std::uint8_t>(header).first(kNdsHeaderCrcRegionEnd));
    header[0x15E] = static_cast<std::uint8_t>(hdr & 0xFF);
    header[0x15F] = static_cast<std::uint8_t>(hdr >> 8);
}

const char* to_string(NdsParseError error) {
    switch (error) {
    case NdsParseError::TooSmall:
        return "input is smaller than the 0x200-byte NDS header";
    }
    return "unknown error";
}

} // namespace bisr::rom
