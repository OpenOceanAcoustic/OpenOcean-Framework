/// @file test_digest.cpp
/// @brief Digest 的完整测试。

#include "openocean/hashing/digest.hpp"
#include <catch2/catch_test_macros.hpp>
#include <sstream>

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

TEST_CASE("Digest: kSize == 32", "[hashing]") {
    REQUIRE(Digest::kSize == 32);
}

TEST_CASE("Digest: from_hex 在输入不足时返回零", "[hashing]") {
    Digest d = Digest::from_hex("abc");  // 太短
    for (auto b : d.bytes) {
        REQUIRE(b == 0);
    }
}
