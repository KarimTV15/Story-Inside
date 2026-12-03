// bisr-rominfo: identify a user-supplied NDS ROM.
//
// Prints the cartridge header, the file's SHA-1, SHA-256 and CRC32, and how
// BISR classifies it (SUPPORTED / IDENTIFIED BUT UNSUPPORTED / INVALID ROM /
// UNKNOWN ROM). Reads the file in chunks; never copies, uploads or writes ROM data.
// Exit code: 0 supported, 1 not supported, 2 usage or read error.
#include "bisr/rom/profiles.h"

#include <cstdio>
#include <iostream>

int main(int argc, char** argv) {
    if (argc != 2) {
        std::cerr << "usage: bisr-rominfo <path-to-your-own-rom.nds>\n";
        return 2;
    }
    const auto rep = bisr::rom::identify_rom_file(argv[1]);
    if (!rep.error.empty()) {
        std::cerr << "error: " << rep.error << "\n";
        return 2;
    }
    if (rep.header) {
        const auto& h = *rep.header;
        std::printf("Title:          %s\n", h.title.c_str());
        std::printf("Game code:      %s (%s)\n", h.game_code.c_str(), bisr::rom::region_of(h.game_code).c_str());
        std::printf("Maker code:     %s\n", h.maker_code.c_str());
        std::printf("ROM version:    %u\n", h.rom_version);
        std::printf("Capacity:       %llu bytes\n", static_cast<unsigned long long>(h.device_capacity_bytes()));
        std::printf("ARM9:           rom=0x%08X entry=0x%08X ram=0x%08X size=0x%X\n", h.arm9.rom_offset,
                    h.arm9.entry_address, h.arm9.ram_address, h.arm9.size);
        std::printf("ARM7:           rom=0x%08X entry=0x%08X ram=0x%08X size=0x%X\n", h.arm7.rom_offset,
                    h.arm7.entry_address, h.arm7.ram_address, h.arm7.size);
        std::printf("ARM9 overlays:  offset=0x%08X size=0x%X (%u entries)\n", h.arm9_overlays.offset,
                    h.arm9_overlays.size, h.arm9_overlays.size / 32u);
        std::printf("Header CRC:     0x%04X (%s)\n", h.header_crc, h.header_crc_valid ? "valid" : "INVALID");
        std::printf("Logo CRC:       0x%04X (%s)\n", h.logo_crc, h.logo_crc_matches_expected ? "ok" : "unexpected");
    }
    std::printf("File size:      %llu bytes\n", static_cast<unsigned long long>(rep.file_size));
    std::printf("CRC32:          %08X\n", rep.crc32);
    std::printf("SHA-1:          %s\n", rep.sha1.c_str());
    std::printf("SHA-256:        %s\n", rep.sha256.c_str());
    if (rep.header) {
        std::printf("Secure area:    %s\n", bisr::rom::to_string(rep.secure_area));
        std::printf("Padding:        %s\n", bisr::rom::to_string(rep.padding));
    }
    std::printf("\nResult:         %s\n", bisr::rom::to_string(rep.id.status));
    std::printf("                %s\n", rep.id.reason.c_str());
    return rep.id.status == bisr::rom::RomStatus::Supported ? 0 : 1;
}
