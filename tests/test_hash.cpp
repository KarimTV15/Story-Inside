#include "bisr/rom/hash.h"
#include "test_framework.h"

#include <algorithm>
#include <string>
#include <string_view>
#include <vector>

using namespace bisr::rom;

namespace {

std::span<const std::uint8_t> bytes(std::string_view s) {
    return {reinterpret_cast<const std::uint8_t*>(s.data()), s.size()};
}

std::string sha1_of(std::string_view s) {
    Sha1 h;
    h.update(bytes(s));
    return to_hex(h.finish());
}

} // namespace

TEST_CASE("sha1: FIPS 180 test vectors") {
    CHECK(sha1_of("") == "DA39A3EE5E6B4B0D3255BFEF95601890AFD80709");
    CHECK(sha1_of("abc") == "A9993E364706816ABA3E25717850C26C9CD0D89D");
    CHECK(sha1_of("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq") ==
          "84983E441C3BD26EBAAE4AA1F95129E5E54670F1");
}

TEST_CASE("sha1: one million 'a' fed in uneven chunks") {
    Sha1 h;
    std::vector<std::uint8_t> a(1000000, 'a');
    std::size_t pos = 0, step = 1;
    while (pos < a.size()) {
        const std::size_t n = std::min(step, a.size() - pos);
        h.update({a.data() + pos, n});
        pos += n;
        step = step * 3 % 997 + 1;
    }
    CHECK(to_hex(h.finish()) == "34AA973CD4C4DAA4F61EEB2BDBAD27316534016F");
}

TEST_CASE("crc32: standard check value") {
    Crc32 c;
    c.update(bytes("123456789"));
    CHECK_EQ(c.value(), std::uint32_t{0xCBF43926});
}

TEST_CASE("sha256: FIPS 180 test vectors") {
    auto sha256_of = [](std::string_view s) {
        Sha256 h;
        h.update(bytes(s));
        return to_hex(h.finish());
    };
    CHECK(sha256_of("") == "E3B0C44298FC1C149AFBF4C8996FB92427AE41E4649B934CA495991B7852B855");
    CHECK(sha256_of("abc") == "BA7816BF8F01CFEA414140DE5DAE2223B00361A396177A9CB410FF61F20015AD");
    CHECK(sha256_of("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq") ==
          "248D6A61D20638B8E5C026930C3E6039A33CE45964FF2167F6ECEDD419DB06C1");
}

TEST_CASE("sha256: one million 'a' fed in uneven chunks") {
    Sha256 h;
    std::vector<std::uint8_t> a(1000000, 'a');
    std::size_t pos = 0, step = 1;
    while (pos < a.size()) {
        const std::size_t n = std::min(step, a.size() - pos);
        h.update({a.data() + pos, n});
        pos += n;
        step = step * 7 % 1009 + 1;
    }
    CHECK(to_hex(h.finish()) == "CDC76E5C9914FB9281A1C7E284D73E67F1809A48A497200E046D39CCC7112CD0");
}
