// bisr-rominfo: identify a user-supplied NDS ROM.
//
// Prints the cartridge header, the file's SHA-1 and CRC32, and whether it is
// the ROM the port supports (Europe CLJP revision 0, untrimmed). Reads the
// file in chunks; never copies, uploads or writes ROM data.
#include "bisr/rom/hash.h"
#include "bisr/rom/nds_header.h"
#include "bisr/rom/supported.h"

#include <array>
#include <cstdio>
#include <fstream>
#include <iostream>
#include <vector>

int main(int argc, char** argv) {
    if (argc != 2) {
        std::cerr << "usage: bisr-rominfo <path-to-your-own-rom.nds>\n";
        return 2;
    }

    std::ifstream in(argv[1], std::ios::binary);
    if (!in) {
        std::cerr << "error: cannot open " << argv[1] << "\n";
        return 2;
    }

    std::array<std::uint8_t, bisr::rom::kNdsHeaderSize> header{};
    std::size_t header_have = 0;
    std::uint64_t size = 0;
    bisr::rom::Sha1 sha1;
    bisr::rom::Crc32 crc;
    std::vector<std::uint8_t> chunk(1 << 20);
    while (in) {
        in.read(reinterpret_cast<char*>(chunk.data()), static_cast<std::streamsize>(chunk.size()));
        const auto n = static_cast<std::size_t>(in.gcount());
        if (n == 0) {
            break;
        }
        const std::span<const std::uint8_t> part(chunk.data(), n);
        for (std::size_t i = 0; header_have < header.size() && i < n; ++i) {
            header[header_have++] = part[i];
        }
        sha1.update(part);
        crc.update(part);
        size += n;
    }

    const auto r = bisr::rom::parse_nds_header(std::span<const std::uint8_t>(header.data(), header_have));
    if (!r) {
        std::cerr << "error: " << bisr::rom::to_string(*r.error) << "\n";
        return 1;
    }
    const auto digest = sha1.finish();
    const std::string sha1_hex = bisr::rom::to_hex(digest);

    const auto& h = *r.header;
    std::printf("Title:          %s\n", h.title.c_str());
    std::printf("Game code:      %s\n", h.game_code.c_str());
    std::printf("Maker code:     %s\n", h.maker_code.c_str());
    std::printf("ROM version:    %u\n", h.rom_version);
    std::printf("File size:      %llu bytes\n", static_cast<unsigned long long>(size));
    std::printf("Capacity:       %llu bytes\n", static_cast<unsigned long long>(h.device_capacity_bytes()));
    std::printf("ARM9:           rom=0x%08X entry=0x%08X ram=0x%08X size=0x%X\n", h.arm9.rom_offset,
                h.arm9.entry_address, h.arm9.ram_address, h.arm9.size);
    std::printf("ARM7:           rom=0x%08X entry=0x%08X ram=0x%08X size=0x%X\n", h.arm7.rom_offset,
                h.arm7.entry_address, h.arm7.ram_address, h.arm7.size);
    std::printf("ARM9 overlays:  offset=0x%08X size=0x%X (%u entries)\n", h.arm9_overlays.offset,
                h.arm9_overlays.size, h.arm9_overlays.size / 32u);
    std::printf("Header CRC:     0x%04X (%s)\n", h.header_crc, h.header_crc_valid ? "valid" : "INVALID");
    std::printf("Logo CRC:       0x%04X (%s)\n", h.logo_crc, h.logo_crc_matches_expected ? "ok" : "unexpected");
    std::printf("CRC32:          %08X\n", crc.value());
    std::printf("SHA-1:          %s\n", sha1_hex.c_str());

    const auto verdict = bisr::rom::check_rom(h, size, sha1_hex);
    std::printf("\nResult:         %s\n", bisr::rom::to_string(verdict));
    return verdict == bisr::rom::RomVerdict::Supported ? 0 : 1;
}
