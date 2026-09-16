/// @file test_hash_builder.cpp
/// @brief HashBuilder 的完整测试。

#include <catch2/catch_test_macros.hpp>
#include <cstring>
#include <string>
#include <vector>

#include "openocean/hashing/hash_builder.hpp"

using namespace openocean::hashing;

TEST_CASE("HashBuilder: 空输入产生有效摘要", "[hashing]") {
    HashBuilder hb;
    Digest d = hb.finalize();
    // 非全零（雪崩初始值保证）
    bool all_zero = true;
    for (auto b : d.bytes) {
        if (b != 0) {
            all_zero = false;
            break;
        }
    }
    REQUIRE_FALSE(all_zero);
}

TEST_CASE("HashBuilder: 相同输入产生相同摘要", "[hashing]") {
    auto hash = [](const std::string& s) {
        HashBuilder hb;
        hb.update(s);
        return hb.finalize();
    };
    REQUIRE(hash("hello world") == hash("hello world"));
    REQUIRE(hash("") == hash(""));
    REQUIRE(hash("abc") == hash("abc"));
}

TEST_CASE("HashBuilder: 不同输入产生不同摘要", "[hashing]") {
    auto hash = [](const std::string& s) {
        HashBuilder hb;
        hb.update(s);
        return hb.finalize();
    };
    REQUIRE(hash("hello") != hash("world"));
    REQUIRE(hash("abc") != hash("abcd"));
    REQUIRE(hash("x") != hash("y"));
}

TEST_CASE("HashBuilder: 增量更新与一次性更新一致", "[hashing]") {
    std::string data = "The quick brown fox jumps over the lazy dog";

    HashBuilder hb1;
    hb1.update(data);
    Digest d1 = hb1.finalize();

    HashBuilder hb2;
    hb2.update(data.substr(0, 20));
    hb2.update(data.substr(20));
    Digest d2 = hb2.finalize();

    REQUIRE(d1 == d2);
}

TEST_CASE("HashBuilder: update_canonical_u64 正常", "[hashing]") {
    auto hash = [](std::uint64_t v) {
        HashBuilder hb;
        hb.update_canonical_u64(v);
        return hb.finalize();
    };
    REQUIRE(hash(0) == hash(0));
    REQUIRE(hash(42) == hash(42));
    REQUIRE(hash(0) != hash(1));
}

TEST_CASE("HashBuilder: update_canonical_f64 正常", "[hashing]") {
    auto hash = [](double v) {
        HashBuilder hb;
        hb.update_canonical_f64(v);
        return hb.finalize();
    };
    REQUIRE(hash(3.14) == hash(3.14));
    REQUIRE(hash(0.0) == hash(0.0));
    REQUIRE(hash(-0.0) == hash(0.0));  // P0: −0.0 规范化为 +0.0
    REQUIRE(hash(1.0) != hash(2.0));
}

TEST_CASE("HashBuilder: 大缓冲（MB 级）", "[hashing][.stress]") {
    std::vector<char> big(1024 * 1024, 'A');  // 1 MB
    HashBuilder hb;
    hb.update(big.data(), big.size());
    Digest d = hb.finalize();
    REQUIRE(d.to_hex().size() == 64);
}

TEST_CASE("HashBuilder: finalize 后重置可复用", "[hashing]") {
    HashBuilder hb;
    hb.update("first");
    Digest d1 = hb.finalize();

    hb.update("second");
    Digest d2 = hb.finalize();

    REQUIRE(d1 != d2);
}

TEST_CASE("HashBuilder: reset 手动重置", "[hashing]") {
    HashBuilder hb;
    hb.update("hello");
    hb.reset();
    // 重置后 finalize 应与直接 finalize 空输入相同
    HashBuilder hb2;
    Digest d1 = hb.finalize();
    Digest d2 = hb2.finalize();
    REQUIRE(d1 == d2);
}

TEST_CASE("HashBuilder: 多类型混合更新", "[hashing]") {
    auto mixed = []() {
        HashBuilder hb;
        hb.update(std::string_view("key"));
        hb.update_canonical_u64(static_cast<std::uint64_t>(42));
        hb.update_canonical_f64(3.14);
        return hb.finalize();
    };

    // 相同序列 = 相同摘要
    REQUIRE(mixed() == mixed());
}

#include "openocean/hashing/sha256.hpp"
TEST_CASE("Streaming SHA256 preserves exact standard file digests", "[hashing][performance]") {
    openocean::hashing::Sha256 hash;
    const std::vector<std::uint8_t> first{'a'}, rest{'b', 'c'};
    hash.update(first);
    hash.update(rest);
    REQUIRE(hash.finalize() ==
            "sha256:ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    REQUIRE(hash.finalize() == openocean::hashing::sha256("abc"));
    const std::string padding(65, 'x');
    openocean::hashing::Sha256 split;
    for (char byte : padding) {
        const auto value = static_cast<std::uint8_t>(byte);
        split.update({&value, 1});
    }
    REQUIRE(split.finalize() == openocean::hashing::sha256(padding));
}
