/// @file test_cache_store.cpp
/// @brief FileCacheStore 的完整测试。

#include "openocean/cache/cache_store.hpp"
#include "openocean/cache/cache_policy.hpp"
#include "openocean/cache/cache_key.hpp"
#include "openocean/cache/fingerprint.hpp"
#include <catch2/catch_test_macros.hpp>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <system_error>

using namespace openocean::cache;
using openocean::ErrorCode;

namespace {
    CacheKey make_key(const std::string& name, const std::string& ver) {
        FingerprintBuilder fb;
        fb.feed_plugin_version(name, ver);
        return CacheKey{fb.finalize().digest, name, ver};
    }

    std::string tmp_root() {
#ifdef _WIN32
        return "C:/Temp/oo_cache_test";
#else
        return "/tmp/oo_cache_test";
#endif
    }

    void clean_root() {
        // 简单清理
        std::error_code ec;
        std::filesystem::remove_all(tmp_root(), ec);
    }
}

TEST_CASE("FileCacheStore: 构造创建目录", "[cache]") {
    clean_root();
    FileCacheStore store(tmp_root());
    // 目录应存在（通过尝试 put 验证）
    auto key = make_key("test", "1.0");
    CacheEntry entry;
    entry.data = {0x01, 0x02, 0x03};
    auto status = store.put(key, entry);
    REQUIRE(status.ok());
    clean_root();
}

TEST_CASE("FileCacheStore: Put 和 Get 往返", "[cache]") {
    clean_root();
    FileCacheStore store(tmp_root());

    auto key = make_key("bellhop", "1.2.3");
    CacheEntry in;
    in.data = {0xDE, 0xAD, 0xBE, 0xEF};

    REQUIRE(store.put(key, in).ok());
    REQUIRE(store.exists(key));

    auto result = store.get(key);
    REQUIRE(result.ok());
    REQUIRE(result.value().data == in.data);
    clean_root();
}

TEST_CASE("FileCacheStore: Get 不存在的 key 返回错误", "[cache]") {
    clean_root();
    FileCacheStore store(tmp_root());

    auto key = make_key("nonexistent", "1.0");
    auto result = store.get(key);
    REQUIRE(result.is_error());
    REQUIRE(result.status().code() == ErrorCode::kFileNotFound);
    clean_root();
}

TEST_CASE("FileCacheStore: Exists 检查", "[cache]") {
    clean_root();
    FileCacheStore store(tmp_root());

    auto key = make_key("test", "1.0");
    REQUIRE_FALSE(store.exists(key));

    store.put(key, CacheEntry{{0x01}, ""});
    REQUIRE(store.exists(key));
    clean_root();
}

TEST_CASE("FileCacheStore: Remove 删除条目", "[cache]") {
    clean_root();
    FileCacheStore store(tmp_root());

    auto key = make_key("test", "1.0");
    store.put(key, CacheEntry{{0x42}, ""});
    REQUIRE(store.exists(key));

    REQUIRE(store.remove(key).ok());
    REQUIRE_FALSE(store.exists(key));
    clean_root();
}

TEST_CASE("FileCacheStore: Remove 不存在的 key 不报错", "[cache]") {
    clean_root();
    FileCacheStore store(tmp_root());

    auto key = make_key("ghost", "1.0");
    REQUIRE(store.remove(key).ok());  // 不应报错
    clean_root();
}

TEST_CASE("FileCacheStore: policy 访问", "[cache]") {
    CachePolicy policy{.ttl = std::chrono::seconds(3600), .max_entries = 1000};
    FileCacheStore store(tmp_root(), policy);
    REQUIRE(store.policy().ttl == std::chrono::seconds(3600));
    REQUIRE(store.policy().max_entries == 1000);
}

TEST_CASE("FileCacheStore: 二进制数据往返（包含零字节）", "[cache]") {
    clean_root();
    FileCacheStore store(tmp_root());

    auto key = make_key("binary", "1.0");
    CacheEntry in;
    for (int i = 0; i < 256; ++i) {
        in.data.push_back(static_cast<std::uint8_t>(i));
    }
    // 中间插入零字节
    in.data[128] = 0x00;

    REQUIRE(store.put(key, in).ok());
    auto out = store.get(key);
    REQUIRE(out.ok());
    REQUIRE(out.value().data == in.data);
    REQUIRE(out.value().data[128] == 0x00);
    clean_root();
}
