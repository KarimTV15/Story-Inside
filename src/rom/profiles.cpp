#include "bisr/rom/profiles.h"

#include <algorithm>
#include <array>
#include <climits>
#include <cstdint>
#include <fstream>
#include <string>
#include <vector>

#include "bisr/rom/hash.h"
#include "bisr/rom/supported.h"

namespace bisr::rom {

namespace {

constexpr std::array<RomProfile, 4> kProfiles{{
    {"eur", "Europe", "CLJP", 0, 134217728ull, "5F35BFBF79A0947740795DD770D99E8EEA3AC85E", true, true,
     "Playable preview: built and started from your ROM (gameplay is still incomplete)"},
    // BISR 0.2.8: hash from the USA decompilation project (bis_usa.sha1, checked by its CI). The
    // recompiler configuration config/usa is derived from that project's; revision and file size
    // are not published, so they are not pinned (setup_game.py compares every code module).
    {"usa", "USA", "CLJE", -1, 0, "099B07D55C43601C4866D475032AB9431356CC5D", true, false,
     "Experimental: the build supports it, but it has not been built or played with a real ROM yet"},
    {"jpn", "Japan", "CLJJ", -1, 0, "", false, false, "Recognised, not supported"},
    {"kor", "Korea", "CLJK", -1, 0, "", false, false, "Recognised, not supported"},
}};

} // namespace

std::span<const RomProfile> rom_profiles() { return kProfiles; }

const RomProfile* find_profile(std::string_view id) {
    for (const auto& p : kProfiles) {
        if (p.id == id) return &p;
    }
    return nullptr;
}

std::string region_of(std::string_view code) {
    if (code.size() != 4) return "Unknown";
    switch (code[3]) {
    case 'E': return "USA";
    case 'P': return "Europe";
    case 'J': return "Japan";
    case 'K': return "Korea";
    case 'U': return "Australia";
    case 'D': return "Germany";
    case 'F': return "France";
    case 'S': return "Spain";
    case 'I': return "Italy";
    default: return "Unknown";
    }
}

const char* to_string(RomStatus s) {
    switch (s) {
    case RomStatus::Supported: return "SUPPORTED";
    case RomStatus::AlternateDump: return "ALTERNATE DUMP - CODE CHECKED DURING BUILD";
    case RomStatus::IdentifiedUnsupported: return "IDENTIFIED BUT UNSUPPORTED";
    case RomStatus::Invalid: return "INVALID ROM";
    case RomStatus::Unknown: return "UNKNOWN ROM";
    }
    return "UNKNOWN ROM";
}

Identification identify(const NdsHeader* header, std::uint64_t file_size, std::string_view sha1) {
    Identification r;
    if (header == nullptr || !header->header_crc_valid) {
        r.status = RomStatus::Invalid;
        r.reason = header == nullptr ? "Not a Nintendo DS ROM: the file is too short or has no cartridge header."
                                     : "Not a valid Nintendo DS ROM: the cartridge header checksum is wrong.";
        return r;
    }
    r.region = region_of(header->game_code);

    // An exact hash match identifies the release regardless of anything else.
    for (const auto& p : kProfiles) {
        if (!p.sha1.empty() && p.sha1 == sha1) {
            r.profile = &p;
            r.status = p.playable ? RomStatus::Supported : RomStatus::IdentifiedUnsupported;
            if (!p.playable) {
                r.reason = std::string(p.status) + ".";
            } else {
                r.reason = std::string("Mario & Luigi: Bowser's Inside Story, ") + std::string(p.region) + " (" +
                           std::string(p.game_code) + "), verified by SHA-1.";
                if (!p.tested_in_game)
                    r.reason += " This release is not fully tested in game yet (short play test only); BUILD GAME also compares every "
                                "code module with BISR's configuration.";
            }
            return r;
        }
    }

    if (header->game_code.rfind("CLJ", 0) != 0) {
        r.status = RomStatus::Unknown;
        r.reason = "A Nintendo DS ROM, but not Mario & Luigi: Bowser's Inside Story (game code " +
                   header->game_code + ").";
        return r;
    }

    r.status = RomStatus::IdentifiedUnsupported;
    for (const auto& p : kProfiles) {
        if (p.game_code != header->game_code) continue;
        r.profile = &p;
        const std::string rel = std::string(p.region) + " (" + std::string(p.game_code) + ")";
        if (!p.playable) {
            r.reason = std::string(p.status) + ".";
        } else if (p.rom_version >= 0 && header->rom_version != p.rom_version) {
            r.reason = rel + " revision " + std::to_string(header->rom_version) + ": BISR can only build revision " +
                       std::to_string(p.rom_version) + ".";
        } else if (p.file_size != 0 && file_size != p.file_size) {
            r.reason = "Wrong file size (trimmed or padded dump; the complete " + rel + " ROM is " +
                       std::to_string(p.file_size) + " bytes).";
        } else if (file_size < header->total_used_rom_size) {
            r.status = RomStatus::Invalid;
            r.reason = "The file is shorter than the game data its header declares: the dump is incomplete or damaged.";
        } else {
            // Right release (and revision/size where pinned), but not the reference file. Dumps of
            // the same cartridge differ in secure-area encryption and padding, so a different SHA-1
            // does not prove different game code. It is not treated as supported: the build
            // compares every code module with BISR's configuration and stops if any differs.
            r.status = RomStatus::AlternateDump;
            r.reason = rel + ", but not the reference dump (SHA-1 differs). BUILD GAME compares every code "
                       "module with the supported version and only continues if all of them match.";
        }
        return r;
    }
    r.reason = "Mario & Luigi: Bowser's Inside Story, but an unknown release (game code " + header->game_code + ").";
    return r;
}

const char* to_string(SecureArea s) {
    switch (s) {
    case SecureArea::Decrypted: return "decrypted";
    case SecureArea::Encrypted: return "encrypted";
    case SecureArea::Unknown: break;
    }
    return "unknown";
}

const char* to_string(Padding p) {
    switch (p) {
    case Padding::None: return "none (no unused space)";
    case Padding::Ff: return "0xFF";
    case Padding::Zero: return "0x00";
    case Padding::Mixed: return "mixed";
    case Padding::Unknown: break;
    }
    return "unknown";
}

SecureArea secure_area_state(std::span<const std::uint8_t> a) {
    static constexpr std::uint8_t kId[8] = {0xFF, 0xDE, 0xFF, 0xE7, 0xFF, 0xDE, 0xFF, 0xE7};
    if (a.size() >= 8 && std::equal(a.begin(), a.begin() + 8, std::begin(kId))) return SecureArea::Decrypted;
    if (a.size() >= 0x800) {
        const auto zeros = std::count(a.begin(), a.begin() + 0x800, std::uint8_t{0});
        return zeros < 100 ? SecureArea::Encrypted : SecureArea::Decrypted;
    }
    return SecureArea::Unknown;
}

RomReport identify_rom_file(const std::filesystem::path& path,
                            const std::function<bool(std::uint64_t, std::uint64_t)>& progress) {
    RomReport rep;
    std::ifstream f(path, std::ios::binary);
    if (!f) {
        rep.error = "The file could not be opened.";
        rep.id.reason = rep.error;
        return rep;
    }
    std::error_code ec;
    const std::uint64_t total = std::filesystem::file_size(path, ec);
    Sha1 sha1;
    Sha256 sha256;
    Crc32 crc;
    std::vector<std::uint8_t> buf(1u << 20);
    std::vector<std::uint8_t> head;
    std::vector<std::uint8_t> arm9_start;
    std::uint64_t arm9_offset = UINT64_MAX, used_size = UINT64_MAX;
    bool pad_ff = false, pad_zero = false, pad_mixed = false;
    std::uint64_t done = 0;
    while (f) {
        f.read(reinterpret_cast<char*>(buf.data()), static_cast<std::streamsize>(buf.size()));
        const auto n = static_cast<std::size_t>(f.gcount());
        if (n == 0) break;
        std::span<const std::uint8_t> chunk{buf.data(), n};
        if (head.size() < kNdsHeaderSize) {
            const std::size_t take = std::min(kNdsHeaderSize - head.size(), n);
            head.insert(head.end(), buf.begin(), buf.begin() + static_cast<std::ptrdiff_t>(take));
        }
        if (head.size() >= kNdsHeaderSize && arm9_offset == UINT64_MAX) {
            if (auto parsed = parse_nds_header(head); parsed.header) {
                arm9_offset = parsed.header->arm9.rom_offset;
                used_size = parsed.header->total_used_rom_size;
            } else {
                arm9_offset = used_size = UINT64_MAX - 1;
            }
        }
        // ARM9 start (secure area) and padding bytes, collected while hashing
        if (arm9_offset < UINT64_MAX - 1 && arm9_start.size() < 0x800) {
            const std::uint64_t want = arm9_offset + arm9_start.size();
            if (want >= done && want < done + n) {
                const std::size_t from = static_cast<std::size_t>(want - done);
                const std::size_t take = std::min<std::size_t>(0x800 - arm9_start.size(), n - from);
                arm9_start.insert(arm9_start.end(), chunk.begin() + static_cast<std::ptrdiff_t>(from),
                                  chunk.begin() + static_cast<std::ptrdiff_t>(from + take));
            }
        }
        if (used_size < UINT64_MAX - 1 && done + n > used_size && !pad_mixed) {
            const std::size_t from = used_size > done ? static_cast<std::size_t>(used_size - done) : 0;
            for (std::size_t i = from; i < n; ++i) {
                const std::uint8_t b = chunk[i];
                if (b == 0xFF) pad_ff = true;
                else if (b == 0) pad_zero = true;
                else { pad_mixed = true; break; }
            }
        }
        sha1.update(chunk);
        sha256.update(chunk);
        crc.update(chunk);
        done += n;
        if (progress && !progress(done, total)) {
            rep.error = "cancelled";
            rep.id.reason = rep.error;
            return rep;
        }
    }
    if (f.bad()) {
        rep.error = "Reading the file failed.";
        rep.id.reason = rep.error;
        return rep;
    }
    rep.file_size = done;
    rep.sha1 = to_hex(sha1.finish());
    rep.sha256 = to_hex(sha256.finish());
    rep.crc32 = crc.value();
    if (auto parsed = parse_nds_header(head)) rep.header = parsed.header;
    if (rep.header) {
        rep.secure_area = secure_area_state(arm9_start);
        if (used_size >= done) rep.padding = Padding::None;
        else if (pad_mixed || (pad_ff && pad_zero)) rep.padding = Padding::Mixed;
        else rep.padding = pad_ff ? Padding::Ff : Padding::Zero;
    }
    rep.id = identify(rep.header ? &*rep.header : nullptr, rep.file_size, rep.sha1);
    return rep;
}

} // namespace bisr::rom
