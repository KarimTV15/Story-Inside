#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>

#include "bisr/rom/nds_header.h"

namespace bisr::rom {

// One known release of Mario & Luigi: Bowser's Inside Story. Identification data only.
// A profile is "playable" only when BISR has a recompiler configuration for exactly that
// binary (function addresses, overlays, symbols differ between releases).
struct RomProfile {
    std::string_view id;          // "eur", "usa", ...; also the build/save folder name
    std::string_view region;      // "Europe", "USA", ...
    std::string_view game_code;   // "CLJP"
    int rom_version;              // -1 = not pinned
    std::uint64_t file_size;      // 0 = not pinned
    std::string_view sha1;        // uppercase hex, empty = no reference hash
    bool playable;                // a recompiler profile exists and is used by the build
    bool tested_in_game;          // BISR 0.2.8: built and played with a real ROM by the project
    std::string_view status;      // one line for the compatibility list
};

std::span<const RomProfile> rom_profiles();
const RomProfile* find_profile(std::string_view id);

enum class RomStatus {
    Supported,               // known playable release, verified by SHA-1
    AlternateDump,           // same release by header (and revision/size where pinned), different
                             // SHA-1: buildable only if every code module matches (checked by
                             // setup_game.py during the build)
    IdentifiedUnsupported,   // Bowser's Inside Story, but a release/dump BISR cannot build
    Invalid,                 // not a readable Nintendo DS ROM (too short, broken header)
    Unknown,                 // a valid DS ROM of another game
};

struct Identification {
    RomStatus status = RomStatus::Invalid;
    const RomProfile* profile = nullptr;   // matched release (also for unsupported ones), or null
    std::string region;                    // from the game code's last letter
    std::string reason;                    // human readable explanation
};

Identification identify(const NdsHeader* header, std::uint64_t file_size, std::string_view sha1_hex);
const char* to_string(RomStatus s);          // "SUPPORTED", "IDENTIFIED BUT UNSUPPORTED", ...
std::string region_of(std::string_view game_code);

// How the dump stores the ARM9 secure area (first 16 KiB of the ARM9 program). Encrypted dumps
// need the player's own ARM7 BIOS so dsd can decrypt them; BISR never ships or copies a BIOS.
enum class SecureArea { Unknown, Decrypted, Encrypted };
const char* to_string(SecureArea s);
SecureArea secure_area_state(std::span<const std::uint8_t> arm9_start);   // same rule as ds-rom 0.8

// Fill byte of the unused space after the game data (header "total used ROM size").
enum class Padding { Unknown, None, Ff, Zero, Mixed };
const char* to_string(Padding p);

// Everything the launcher shows about a file. Reads the file, never writes it.
struct RomReport {
    std::string error;                 // set when the file could not be read
    std::optional<NdsHeader> header;
    std::uint64_t file_size = 0;
    std::string sha1, sha256;          // uppercase hex
    std::uint32_t crc32 = 0;
    SecureArea secure_area = SecureArea::Unknown;
    Padding padding = Padding::Unknown;
    Identification id;

    // True when BUILD GAME needs the player's ARM7 BIOS (alternate dump, encrypted secure area).
    bool needs_arm7_bios() const {
        return id.status == RomStatus::AlternateDump && secure_area == SecureArea::Encrypted;
    }
};

// progress(done, total) is called during hashing; returning false cancels (error = "cancelled").
RomReport identify_rom_file(const std::filesystem::path& path,
                            const std::function<bool(std::uint64_t, std::uint64_t)>& progress = {});

} // namespace bisr::rom
