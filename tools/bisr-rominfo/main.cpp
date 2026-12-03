// bisr-rominfo: print the cartridge header of a user-supplied NDS ROM.
// Reads only the 0x200-byte header. Never copies or writes ROM data.
#include "bisr/rom/nds_header.h"

#include <array>
#include <cstdio>
#include <fstream>
#include <iostream>

int main(int argc, char** argv) {
    if (argc != 2) {
        std::cerr << "usage: bisr-rominfo <path-to-your-own-rom.nds>\n";
        return 2;
    }

    std::ifstream in(argv[1], std::ios::binary);
    if (!in) {
        std::cerr << "error: cannot open " << argv[1] << "\n";
        return 1;
    }

    std::array<std::uint8_t, bisr::rom::kNdsHeaderSize> buf{};
    in.read(reinterpret_cast<char*>(buf.data()), static_cast<std::streamsize>(buf.size()));
    const auto n = static_cast<std::size_t>(in.gcount());

    const auto r = bisr::rom::parse_nds_header(std::span<const std::uint8_t>(buf.data(), n));
    if (!r) {
        std::cerr << "error: " << bisr::rom::to_string(*r.error) << "\n";
        return 1;
    }

    const auto& h = *r.header;
    std::printf("Title:          %s\n", h.title.c_str());
    std::printf("Game code:      %s\n", h.game_code.c_str());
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
    return h.header_crc_valid ? 0 : 1;
}
