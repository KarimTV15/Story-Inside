#include "bisr/rom/supported.h"
#include "test_framework.h"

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
constexpr std::string_view kSha = "5F35BFBF79A0947740795DD770D99E8EEA3AC85E";

} // namespace

TEST_CASE("supported: exact European rev 0 dump is accepted") {
    CHECK(check_rom(header("CLJP", 0), kFull, kSha) == RomVerdict::Supported);
}

TEST_CASE("supported: USA and Japanese versions are rejected") {
    CHECK(check_rom(header("CLJE", 0), kFull, kSha) == RomVerdict::WrongGame);
    CHECK(check_rom(header("CLJJ", 0), kFull, kSha) == RomVerdict::WrongGame);
}

TEST_CASE("supported: other revision, trimmed dump, modified dump, bad header") {
    CHECK(check_rom(header("CLJP", 1), kFull, kSha) == RomVerdict::WrongRevision);
    CHECK(check_rom(header("CLJP", 0), kFull / 2, kSha) == RomVerdict::Trimmed);
    CHECK(check_rom(header("CLJP", 0), kFull, "0000000000000000000000000000000000000000") ==
          RomVerdict::HashMismatch);
    CHECK(check_rom(header("CLJP", 0, false), kFull, kSha) == RomVerdict::BadHeader);
}
