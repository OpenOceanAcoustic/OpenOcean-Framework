/// @file test_digest.cpp
/// @brief Digest 的完整测试。

#include <catch2/catch_test_macros.hpp>
#include <sstream>
#include <stdexcept>

#include "openocean/hashing/digest.hpp"

using namespace openocean::hashing;

TEST_CASE("Digest: 默认构造全零", "[hashing]") {
    Digest d;
    for (auto b : d.bytes) {
        REQUIRE(b == 0);
    }
}

TEST_CASE("Digest: to_hex 和 from_hex 往返", "[hashing]") {
    Digest d1;
    for (std::size_t i = 0; i < Digest::kSize; ++i) {
        d1.bytes[i] = static_cast<std::uint8_t>(i * 7 + 13);
    }
    std::string hex = d1.to_hex();
    REQUIRE(hex.size() == Digest::kSize * 2);

    Digest d2 = Digest::from_hex(hex);
    REQUIRE(d1 == d2);
}

TEST_CASE("Digest: 相同摘要相等", "[hashing]") {
    Digest d1, d2;
    d1.bytes[0] = 0xAB;
    d2.bytes[0] = 0xAB;
    REQUIRE(d1 == d2);
}

TEST_CASE("Digest: 不同摘要不等", "[hashing]") {
    Digest d1, d2;
    d1.bytes[0] = 0xAB;
    d2.bytes[0] = 0xCD;
    REQUIRE(d1 != d2);
}

TEST_CASE("Digest: short_hex 返回 8 字符 + ...", "[hashing]") {
    Digest d;
    d.bytes[0] = 0xDE;
    d.bytes[1] = 0xAD;
    d.bytes[2] = 0xBE;
    d.bytes[3] = 0xEF;
    std::string s = d.short_hex();
    REQUIRE(s.find("deadbeef") != std::string::npos);
    REQUIRE(s.find("...") != std::string::npos);
}

TEST_CASE("Digest: kSize == 32", "[hashing]") { REQUIRE(Digest::kSize == 32); }

TEST_CASE("Digest: malformed text never becomes a zero digest", "[hashing][structured]") {
    for (const auto& text : {std::string("abc"), std::string(65, '0'), std::string(63, '0') + "g",
                             std::string("+1") + std::string(62, '0')}) {
        REQUIRE_FALSE(Digest::parse_hex(text).ok());
        REQUIRE_THROWS_AS(Digest::from_hex(text), std::invalid_argument);
    }
    REQUIRE(Digest::parse_hex(std::string(64, 'A')).ok());
}
TEST_CASE("Digest: algorithm identity is distinct from its bytes", "[hashing][structured]") {
    auto sha = ContentDigest::parse("sha256:" + std::string(64, '0'));
    auto xxh = ContentDigest::parse("xxh64x4:" + std::string(64, '0'));
    REQUIRE(sha.ok());
    REQUIRE(xxh.ok());
    REQUIRE_FALSE(sha.value() == xxh.value());
    REQUIRE(sha.value().to_string() == "sha256:" + std::string(64, '0'));
    REQUIRE_FALSE(ContentDigest::parse("unknown:" + std::string(64, '0')).ok());
}
