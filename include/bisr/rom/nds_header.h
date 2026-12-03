// Nintendo DS cartridge header parser.
//
// Implements the publicly documented header layout (see GBATEK,
// "DS Cartridge Header"). Contains no game data. The parser only reads
// bytes supplied by the caller, e.g. from a ROM the user dumped themselves.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>

namespace bisr::rom {

inline constexpr std::size_t kNdsHeaderSize = 0x200;
inline constexpr std::size_t kNdsHeaderCrcRegionEnd = 0x15E; // CRC covers [0x000, 0x15E)
inline constexpr std::size_t kNdsLogoOffset = 0x0C0;
inline constexpr std::size_t kNdsLogoSize = 0x9C;
inline constexpr std::uint16_t kNdsExpectedLogoCrc = 0xCF56;

struct NdsBinarySection {
    std::uint32_t rom_offset = 0;
    std::uint32_t entry_address = 0;
    std::uint32_t ram_address = 0;
    std::uint32_t size = 0;
};

struct NdsTable {
    std::uint32_t offset = 0;
    std::uint32_t size = 0;
};

struct NdsHeader {
    std::string title;       // up to 12 ASCII chars, trailing NULs stripped
    std::string game_code;   // 4 ASCII chars, e.g. "AXXE"
    std::string maker_code;  // 2 ASCII chars
    std::uint8_t unit_code = 0;
    std::uint8_t device_capacity = 0;
    std::uint8_t rom_version = 0;

    NdsBinarySection arm9;
    NdsBinarySection arm7;
    NdsTable fnt;           // file name table
    NdsTable fat;           // file allocation table
    NdsTable arm9_overlays; // ARM9 overlay table
    NdsTable arm7_overlays; // ARM7 overlay table

    std::uint32_t icon_title_offset = 0;
    std::uint32_t total_used_rom_size = 0;
    std::uint32_t header_size = 0;

    std::uint16_t logo_crc = 0;
    std::uint16_t header_crc = 0;

    // Results of validation performed during parsing.
    bool header_crc_valid = false;
    bool logo_crc_matches_expected = false;

    // Capacity in bytes encoded by device_capacity (128 KiB << n).
    std::uint64_t device_capacity_bytes() const;

    // e.g. "AXXE rev 1"
    std::string revision_string() const;
};

enum class NdsParseError {
    TooSmall,
};

struct NdsParseResult {
    std::optional<NdsHeader> header;
    std::optional<NdsParseError> error;

    explicit operator bool() const { return header.has_value(); }
};

// Parses the first 0x200 bytes of `data`. Never throws.
NdsParseResult parse_nds_header(std::span<const std::uint8_t> data);

// Recomputes and writes both CRC fields into a 0x200-byte header buffer.
// Used to build synthetic test fixtures; never needed for real ROMs.
void write_nds_header_crcs(std::span<std::uint8_t, kNdsHeaderSize> header);

const char* to_string(NdsParseError error);

} // namespace bisr::rom
