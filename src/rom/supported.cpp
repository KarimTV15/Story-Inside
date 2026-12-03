#include "bisr/rom/supported.h"

namespace bisr::rom {

RomVerdict check_rom(const NdsHeader& header, std::uint64_t file_size, std::string_view sha1_hex) {
    if (!header.header_crc_valid) {
        return RomVerdict::BadHeader;
    }
    if (header.game_code != kSupportedRom.game_code) {
        return RomVerdict::WrongGame;
    }
    if (header.rom_version != kSupportedRom.rom_version) {
        return RomVerdict::WrongRevision;
    }
    if (file_size != kSupportedRom.file_size) {
        return RomVerdict::Trimmed;
    }
    if (sha1_hex != kSupportedRom.sha1) {
        return RomVerdict::HashMismatch;
    }
    return RomVerdict::Supported;
}

const char* to_string(RomVerdict v) {
    switch (v) {
    case RomVerdict::Supported:
        return "SUPPORTED: Europe CLJP revision 0, verified by SHA-1";
    case RomVerdict::WrongGame:
        return "NOT SUPPORTED: different game code (only the European CLJP version works)";
    case RomVerdict::WrongRevision:
        return "NOT SUPPORTED: CLJP, but not revision 0";
    case RomVerdict::Trimmed:
        return "NOT SUPPORTED: wrong file size (trimmed or padded dump; need the full 134217728-byte ROM)";
    case RomVerdict::HashMismatch:
        return "NOT SUPPORTED: header and size match, but SHA-1 differs (bad, patched or modified dump)";
    case RomVerdict::BadHeader:
        return "NOT SUPPORTED: invalid cartridge header";
    }
    return "unknown";
}

} // namespace bisr::rom
