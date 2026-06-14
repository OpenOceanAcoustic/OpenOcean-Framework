/// @file test_fingerprint.cpp
/// @brief Fingerprint + FingerprintBuilder + CacheKey 完整测试。

#include "openocean/cache/fingerprint.hpp"
#include "openocean/cache/cache_key.hpp"
#include <catch2/catch_test_macros.hpp>

using namespace openocean::cache;
using namespace openocean::hashing;

TEST_CASE("FingerprintBuilder: 空构建产生有效指纹", "[cache]") {
    FingerprintBuilder fb;
    auto fp = fb.finalize();
    REQUIRE_FALSE(fp.to_hex().empty());
    REQUIRE(fp.to_hex().size() == 64);  // 256 bits = 64 hex
}

TEST_CASE("FingerprintBuilder: 相同输入相同指纹", "[cache]") {
    auto build = []() {
        FingerprintBuilder fb;
        fb.feed_input_param("frequency", 1000.0);
        fb.feed_input_param("depth", 50.0);
        fb.feed_plugin_version("bellhop", "1.2.3");
        return fb.finalize();
    };
    REQUIRE(build() == build());
}

TEST_CASE("FingerprintBuilder: 不同参数不同指纹", "[cache]") {
    auto fp1 = []() {
        FingerprintBuilder fb;
        fb.feed_input_param("freq", 1000.0);
        return fb.finalize();
    }();
    auto fp2 = []() {
        FingerprintBuilder fb;
        fb.feed_input_param("freq", 2000.0);  // 不同值
        return fb.finalize();
    }();
    REQUIRE_FALSE(fp1 == fp2);
}

TEST_CASE("FingerprintBuilder: 插件版本变化导致指纹变化", "[cache]") {
    auto fp1 = []() {
        FingerprintBuilder fb;
        fb.feed_plugin_version("bellhop", "1.0.0");
        return fb.finalize();
    }();
    auto fp2 = []() {
        FingerprintBuilder fb;
        fb.feed_plugin_version("bellhop", "2.0.0");
        return fb.finalize();
    }();
    REQUIRE_FALSE(fp1 == fp2);
}

TEST_CASE("FingerprintBuilder: Schema 版本变化导致指纹变化", "[cache]") {
    auto fp1 = []() {
        FingerprintBuilder fb;
        fb.feed_schema_version("SSP", 1);
        return fb.finalize();
    }();
    auto fp2 = []() {
        FingerprintBuilder fb;
        fb.feed_schema_version("SSP", 2);
        return fb.finalize();
    }();
    REQUIRE_FALSE(fp1 == fp2);
}

TEST_CASE("FingerprintBuilder: upstream digest 影响指纹", "[cache]") {
    Digest upstream1, upstream2;
    upstream1.bytes[0] = 0xAA;
    upstream2.bytes[0] = 0xBB;

    FingerprintBuilder fb1;
    fb1.feed_upstream_digest(upstream1);
    auto fp1 = fb1.finalize();

    FingerprintBuilder fb2;
    fb2.feed_upstream_digest(upstream2);
    auto fp2 = fb2.finalize();

    REQUIRE_FALSE(fp1 == fp2);
}

TEST_CASE("FingerprintBuilder: 字符串和整数参数", "[cache]") {
    FingerprintBuilder fb1;
    fb1.feed_input_param("mode", "coherent");
    fb1.feed_input_param("nrays", static_cast<std::int64_t>(1000));
    auto fp1 = fb1.finalize();

    FingerprintBuilder fb2;
    fb2.feed_input_param("mode", "coherent");
    fb2.feed_input_param("nrays", static_cast<std::int64_t>(1000));
    auto fp2 = fb2.finalize();

    REQUIRE(fp1 == fp2);
}

TEST_CASE("CacheKey: to_string 格式", "[cache]") {
    FingerprintBuilder fb;
    fb.feed_plugin_version("bellhop", "1.2.3");
    auto fp = fb.finalize();

    CacheKey key{fp.digest, "bellhop", "1.2.3"};
    std::string s = key.to_string();
    REQUIRE(s.find("bellhop") != std::string::npos);
    REQUIRE(s.find("1.2.3") != std::string::npos);
}
