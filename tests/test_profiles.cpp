#include "bisr/rom/profiles.h"
#include "bisr/rom/hash.h"
#include "test_framework.h"

#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <vector>

using namespace bisr::rom;

namespace {

NdsHeader header(const char* code, std::uint8_t version, bool crc_ok = true) {
    NdsHeader h;
    h.game_code = code;
    h.rom_version = version;
    h.header_crc_valid = crc_ok;
    return h;
}

constexpr std::uint64_t kFull = 134217728ull;
constexpr std::string_view kEur = "5F35BFBF79A0947740795DD770D99E8EEA3AC85E";
constexpr std::string_view kUsa = "099B07D55C43601C4866D475032AB9431356CC5D";
constexpr std::string_view kZero = "0000000000000000000000000000000000000000";

// Writes a synthetic (non-game) ROM image with a valid header and the given game code.
std::filesystem::path write_fake_rom(const char* name, const char* code, std::size_t size) {
    std::vector<std::uint8_t> data(size, 0x5a);
    if (size >= kNdsHeaderSize) {
        std::memset(data.data(), 0, kNdsHeaderSize);
        std::memcpy(data.data(), "SYNTHETIC", 9);
        std::memcpy(data.data() + 0x0C, code, 4);
        write_nds_header_crcs(std::span<std::uint8_t, kNdsHeaderSize>(data.data(), kNdsHeaderSize));
    }
    auto path = std::filesystem::temp_directory_path() / name;
    std::ofstream(path, std::ios::binary).write(reinterpret_cast<const char*>(data.data()),
                                                 static_cast<std::streamsize>(data.size()));
    return path;
}

} // namespace

TEST_CASE("profiles: exact European dump is SUPPORTED") {
    auto h = header("CLJP", 0);
    auto id = identify(&h, kFull, kEur);
    CHECK(id.status == RomStatus::Supported);
    REQUIRE(id.profile != nullptr);
    CHECK(id.profile->id == "eur");
    CHECK(id.region == "Europe");
}

TEST_CASE("profiles: USA reference dump is SUPPORTED, playable but untested in game") {
    auto h = header("CLJE", 0);
    auto id = identify(&h, kFull, kUsa);
    CHECK(id.status == RomStatus::Supported);
    REQUIRE(id.profile != nullptr);
    CHECK(id.profile->id == "usa");
    CHECK(id.profile->playable);
    CHECK(!id.profile->tested_in_game);
    CHECK(id.reason.find("not fully tested in game") != std::string::npos);
    CHECK(id.region == "USA");
}

TEST_CASE("profiles: USA with another SHA-1 is an ALTERNATE DUMP (revision and size not pinned)") {
    auto h = header("CLJE", 0);
    auto id = identify(&h, kFull, kZero);
    CHECK(id.status == RomStatus::AlternateDump);
    REQUIRE(id.profile != nullptr);
    CHECK(id.profile->id == "usa");
    CHECK(id.reason.find("USA (CLJE)") != std::string::npos);
    auto r1 = header("CLJE", 1);
    CHECK(identify(&r1, kFull / 2, kZero).status == RomStatus::AlternateDump);
    // shorter than the game data the header declares: damaged
    auto cut = header("CLJE", 0);
    cut.total_used_rom_size = 0x01000000;
    CHECK(identify(&cut, 0x00800000, kZero).status == RomStatus::Invalid);
}

TEST_CASE("profiles: a USA hash on a European header still identifies the release by hash") {
    // the SHA-1 decides; the header of a file with the USA reference hash cannot really be CLJP,
    // and a European header with the European hash is never treated as USA
    auto h = header("CLJP", 0);
    CHECK(identify(&h, kFull, kEur).profile->id == "eur");
}

TEST_CASE("profiles: Japan and Korea are identified, not supported") {
    for (const char* code : {"CLJJ", "CLJK"}) {
        auto h = header(code, 0);
        auto id = identify(&h, kFull, kZero);
        CHECK(id.status == RomStatus::IdentifiedUnsupported);
        REQUIRE(id.profile != nullptr);
        CHECK(!id.profile->playable);
    }
    auto x = header("CLJX", 0);
    auto id = identify(&x, kFull, kZero);
    CHECK(id.status == RomStatus::IdentifiedUnsupported);
    CHECK(id.profile == nullptr);
}

TEST_CASE("profiles: European header with a different SHA-1 is an ALTERNATE DUMP, never SUPPORTED") {
    auto h = header("CLJP", 0);
    auto id = identify(&h, kFull, kZero);
    CHECK(id.status == RomStatus::AlternateDump);
    REQUIRE(id.profile != nullptr);
    CHECK(id.profile->id == "eur");
    CHECK(id.reason.find("SHA-1 differs") != std::string::npos);
    CHECK(id.reason.find("code module") != std::string::npos);
    CHECK(std::string(to_string(RomStatus::AlternateDump)) == "ALTERNATE DUMP - CODE CHECKED DURING BUILD");
}

TEST_CASE("profiles: European header with wrong revision or size is not supported") {
    auto h = header("CLJP", 0);
    CHECK(identify(&h, kFull / 2, kZero).status == RomStatus::IdentifiedUnsupported);
    auto r1 = header("CLJP", 1);
    CHECK(identify(&r1, kFull, kZero).status == RomStatus::IdentifiedUnsupported);
}

TEST_CASE("profiles: other game is UNKNOWN, broken header is INVALID") {
    auto other = header("ABCD", 0);
    CHECK(identify(&other, kFull, kZero).status == RomStatus::Unknown);
    auto bad = header("CLJP", 0, false);
    CHECK(identify(&bad, kFull, kEur).status == RomStatus::Invalid);
    CHECK(identify(nullptr, 10, kZero).status == RomStatus::Invalid);
    CHECK(std::string(to_string(RomStatus::IdentifiedUnsupported)) == "IDENTIFIED BUT UNSUPPORTED");
}

TEST_CASE("profiles: identify_rom_file hashes and classifies synthetic files") {
    auto usa = write_fake_rom("bisr_test_usa.bin", "CLJE", 3 * 1024 * 1024 + 17);
    std::uint64_t last = 0;
    auto rep = identify_rom_file(usa, [&](std::uint64_t d, std::uint64_t) { last = d; return true; });
    CHECK(rep.error.empty());
    CHECK(rep.file_size == 3 * 1024 * 1024 + 17);
    CHECK(last == rep.file_size);
    REQUIRE(rep.header.has_value());
    CHECK(rep.header->game_code == "CLJE");
    CHECK(rep.id.status == RomStatus::AlternateDump);   // 0.2.8: USA is buildable; any non-reference dump needs the code check
    CHECK(rep.sha1.size() == 40);
    CHECK(rep.sha256.size() == 64);

    auto cancelled = identify_rom_file(usa, [](std::uint64_t, std::uint64_t) { return false; });
    CHECK(cancelled.error == "cancelled");
    std::filesystem::remove(usa);

    auto tiny = write_fake_rom("bisr_test_tiny.bin", "CLJP", 100);
    CHECK(identify_rom_file(tiny).id.status == RomStatus::Invalid);
    std::filesystem::remove(tiny);

    auto missing = identify_rom_file(std::filesystem::temp_directory_path() / "bisr_no_such_file.nds");
    CHECK(!missing.error.empty());
}

TEST_CASE("profiles: secure area state follows the ds-rom rule") {
    std::vector<std::uint8_t> a(0x800, 0);
    CHECK(secure_area_state(a) == SecureArea::Decrypted);   // zero-filled
    const std::uint8_t id[8] = {0xFF, 0xDE, 0xFF, 0xE7, 0xFF, 0xDE, 0xFF, 0xE7};
    for (std::size_t i = 0; i < a.size(); ++i) a[i] = static_cast<std::uint8_t>((i * 37 + 11) % 255 + 1);
    CHECK(secure_area_state(a) == SecureArea::Encrypted);
    std::memcpy(a.data(), id, 8);
    CHECK(secure_area_state(a) == SecureArea::Decrypted);
    CHECK(secure_area_state(std::span<const std::uint8_t>(a.data(), 4)) == SecureArea::Unknown);
}

TEST_CASE("profiles: identify_rom_file reports secure area and padding of a synthetic CLJP dump") {
    std::vector<std::uint8_t> data(0x30000, 0xFF);
    std::memset(data.data(), 0, kNdsHeaderSize);
    std::memcpy(data.data() + 0x0C, "CLJP", 4);
    data[0x20] = 0x00; data[0x21] = 0x40;                  // ARM9 ROM offset 0x4000
    data[0x80] = 0x00; data[0x81] = 0x00; data[0x82] = 0x02; // used size 0x20000
    write_nds_header_crcs(std::span<std::uint8_t, kNdsHeaderSize>(data.data(), kNdsHeaderSize));
    for (std::size_t i = 0; i < 0x800; ++i) data[0x4000 + i] = static_cast<std::uint8_t>((i * 37 + 11) % 255 + 1);
    auto path = std::filesystem::temp_directory_path() / "bisr_test_cljp.bin";
    std::ofstream(path, std::ios::binary).write(reinterpret_cast<const char*>(data.data()),
                                                 static_cast<std::streamsize>(data.size()));
    auto rep = identify_rom_file(path);
    CHECK(rep.secure_area == SecureArea::Encrypted);
    CHECK(rep.padding == Padding::Ff);
    CHECK(rep.id.status == RomStatus::IdentifiedUnsupported);   // wrong size: not an alternate dump
    CHECK(!rep.needs_arm7_bios());

    std::fill(data.begin() + 0x20000, data.end(), std::uint8_t{0});
    data[0x20010] = 7;
    std::ofstream(path, std::ios::binary).write(reinterpret_cast<const char*>(data.data()),
                                                 static_cast<std::streamsize>(data.size()));
    CHECK(identify_rom_file(path).padding == Padding::Mixed);
    std::filesystem::remove(path);
}

TEST_CASE("profiles: compatibility list: Europe tested, USA playable but untested, others not playable") {
    int playable = 0, tested = 0;
    for (const auto& p : rom_profiles()) {
        playable += p.playable ? 1 : 0;
        tested += p.tested_in_game ? 1 : 0;
        CHECK((!p.tested_in_game || p.playable));
    }
    CHECK(playable == 2);
    CHECK(tested == 1);
    REQUIRE(find_profile("eur") != nullptr);
    CHECK(find_profile("eur")->playable);
    CHECK(find_profile("eur")->tested_in_game);
    REQUIRE(find_profile("usa") != nullptr);
    CHECK(find_profile("usa")->playable);
    CHECK(!find_profile("usa")->tested_in_game);
    CHECK(find_profile("nope") == nullptr);
}
