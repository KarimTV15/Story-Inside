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

TEST_CASE("profiles: USA is identified but not playable, even with its reference hash") {
    auto h = header("CLJE", 0);
    auto id = identify(&h, kFull, "099B07D55C43601C4866D475032AB9431356CC5D");
    CHECK(id.status == RomStatus::IdentifiedUnsupported);
    REQUIRE(id.profile != nullptr);
    CHECK(id.profile->id == "usa");
    CHECK(!id.profile->playable);
    auto other = identify(&h, kFull, kZero);
    CHECK(other.status == RomStatus::IdentifiedUnsupported);
    CHECK(other.region == "USA");
}

TEST_CASE("profiles: European header with wrong hash, revision or size is not supported") {
    auto h = header("CLJP", 0);
    CHECK(identify(&h, kFull, kZero).status == RomStatus::IdentifiedUnsupported);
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
    CHECK(rep.id.status == RomStatus::IdentifiedUnsupported);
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

TEST_CASE("profiles: compatibility list has exactly one playable release") {
    int playable = 0;
    for (const auto& p : rom_profiles()) playable += p.playable ? 1 : 0;
    CHECK(playable == 1);
    REQUIRE(find_profile("eur") != nullptr);
    CHECK(find_profile("eur")->playable);
    CHECK(find_profile("nope") == nullptr);
}
