#pragma once

#include <cstdint>
#include <string_view>

#include "bisr/rom/nds_header.h"

namespace bisr::rom {

// The one ROM the port supports (same as upstream bis-recomp's setup check):
// Mario & Luigi: Bowser's Inside Story, Europe, game code CLJP, revision 0,
// untrimmed 128 MiB dump. Only identification data - no game content.
struct SupportedRom {
    std::string_view game_code;
    std::uint8_t rom_version;
    std::uint64_t file_size;
    std::string_view sha1;   // uppercase hex
    std::uint32_t crc32;
};

inline constexpr SupportedRom kSupportedRom{
    "CLJP", 0, 134217728ull, "5F35BFBF79A0947740795DD770D99E8EEA3AC85E", 0x9C2F90A6u};

enum class RomVerdict {
    Supported,          // header, size and SHA-1 all match
    WrongGame,          // different game code
    WrongRevision,      // CLJP, but another ROM version
    Trimmed,            // CLJP rev 0, but not the full 128 MiB
    HashMismatch,       // right header and size, but the content differs (bad or modified dump)
    BadHeader,          // header CRC invalid
};

RomVerdict check_rom(const NdsHeader& header, std::uint64_t file_size, std::string_view sha1_hex);
const char* to_string(RomVerdict v);

} // namespace bisr::rom
