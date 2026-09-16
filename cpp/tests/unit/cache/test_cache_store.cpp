/// @file test_cache_store.cpp
/// @brief FileCacheStore 的完整测试。

#include <atomic>
#include <catch2/catch_test_macros.hpp>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <iterator>
#include <limits>
#include <system_error>
#include <thread>

#include "openocean/cache/cache_key.hpp"
#include "openocean/cache/cache_policy.hpp"
#include "openocean/cache/cache_store.hpp"
#include "openocean/cache/fingerprint.hpp"

using namespace openocean::cache;
using openocean::ErrorCode;

namespace {
struct TempCacheRoot {
    TempCacheRoot() {
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        path = std::filesystem::temp_directory_path() /
               ("openocean_cache_store_" + std::to_string(stamp));
        std::filesystem::create_directories(path);
    }

    ~TempCacheRoot() {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
    }

    std::filesystem::path path;
};

CacheKey make_key(const std::string& name, const std::string& ver) {
    FingerprintBuilder fb;
    fb.feed_plugin_version(name, ver);
    return CacheKey{fb.finalize().digest, name, ver};
}

void set_data(CacheEntry& entry, std::initializer_list<std::uint8_t> data) {
    entry.data.clear();
    entry.data.reserve(data.size());
    for (auto byte : data) {
        entry.data.push_back(byte);
    }
}

CacheEntry cache_entry(std::initializer_list<std::uint8_t> data, std::string content_type) {
    CacheEntry entry;
    set_data(entry, data);
    entry.content_type = std::move(content_type);
    entry.producer = "test_cache_store";
    return entry;
}

std::filesystem::path only_cache_file(const std::filesystem::path& root) {
    for (const auto& entry : std::filesystem::recursive_directory_iterator(root)) {
        if (entry.is_regular_file() && entry.path().extension() == ".cache") {
            return entry.path();
        }
    }
    return {};
}
}  // namespace

TEST_CASE("FileCacheStore: 构造创建目录", "[cache]") {
    TempCacheRoot temp;
    FileCacheStore store(temp.path.string());
    // 目录应存在（通过尝试 put 验证）
    auto key = make_key("test", "1.0");
    CacheEntry entry;
    set_data(entry, {0x01, 0x02, 0x03});
    auto status = store.put(key, entry);
    REQUIRE(status.ok());
}

TEST_CASE("FileCacheStore: Put 和 Get 往返", "[cache]") {
    TempCacheRoot temp;
    FileCacheStore store(temp.path.string());

    auto key = make_key("compute", "1.2.3");
    CacheEntry in;
    set_data(in, {0xDE, 0xAD, 0xBE, 0xEF});
    in.content_type = "application/vnd.openocean.cache+json";

    REQUIRE(store.put(key, in).ok());
    REQUIRE(store.exists(key));

    auto result = store.get(key);
    REQUIRE(result.ok());
    REQUIRE(result.value().data == in.data);
    REQUIRE(result.value().content_type == in.content_type);
}

TEST_CASE("FileCacheStore: metadata round-trips with payload", "[cache]") {
    TempCacheRoot temp;
    FileCacheStore store(temp.path.string());

    auto key = make_key("metadata", "2.0");
    CacheEntry in;
    set_data(in, {0x01, 0x02, 0x03});
    in.content_type = "application/json";
    in.producer = "openocean.m10.test";
    in.schema_version = 7;
    in.created_unix_millis = 123456789;

    REQUIRE(store.put(key, in).ok());

    auto out = store.get(key);
    REQUIRE(out.ok());
    REQUIRE(out.value().data == in.data);
    REQUIRE(out.value().content_type == in.content_type);
    REQUIRE(out.value().producer == in.producer);
    REQUIRE(out.value().schema_version == in.schema_version);
    REQUIRE(out.value().created_unix_millis == in.created_unix_millis);
}

TEST_CASE("FileCacheStore: put fills missing created time", "[cache]") {
    TempCacheRoot temp;
    FileCacheStore store(temp.path.string());

    auto key = make_key("created", "1.0");
    CacheEntry in;
    set_data(in, {0x01});
    in.content_type = "application/octet-stream";
    in.created_unix_millis = 0;

    REQUIRE(store.put(key, in).ok());
    auto out = store.get(key);
    REQUIRE(out.ok());
    REQUIRE(out.value().created_unix_millis > 0);
}

TEST_CASE("FileCacheStore: Get 不存在的 key 返回错误", "[cache]") {
    TempCacheRoot temp;
    FileCacheStore store(temp.path.string());

    auto key = make_key("nonexistent", "1.0");
    auto result = store.get(key);
    REQUIRE(result.is_error());
    REQUIRE(result.status().code() == ErrorCode::kFileNotFound);
}

TEST_CASE("FileCacheStore: Exists 检查", "[cache]") {
    TempCacheRoot temp;
    FileCacheStore store(temp.path.string());

    auto key = make_key("test", "1.0");
    REQUIRE_FALSE(store.exists(key));

    store.put(key, cache_entry({0x01}, ""));
    REQUIRE(store.exists(key));
}

TEST_CASE("FileCacheStore: Remove 删除条目", "[cache]") {
    TempCacheRoot temp;
    FileCacheStore store(temp.path.string());

    auto key = make_key("test", "1.0");
    store.put(key, cache_entry({0x42}, ""));
    REQUIRE(store.exists(key));

    REQUIRE(store.remove(key).ok());
    REQUIRE_FALSE(store.exists(key));
}

TEST_CASE("FileCacheStore: Remove 不存在的 key 不报错", "[cache]") {
    TempCacheRoot temp;
    FileCacheStore store(temp.path.string());

    auto key = make_key("ghost", "1.0");
    REQUIRE(store.remove(key).ok());  // 不应报错
}

TEST_CASE("FileCacheStore: policy 访问", "[cache]") {
    TempCacheRoot temp;
    CachePolicy policy{.ttl = std::chrono::seconds(3600), .max_entries = 1000};
    FileCacheStore store(temp.path.string(), policy);
    REQUIRE(store.policy().ttl == std::chrono::seconds(3600));
    REQUIRE(store.policy().max_entries == 1000);
}

TEST_CASE("FileCacheStore: TTL policy hides expired entries", "[cache]") {
    TempCacheRoot temp;
    CachePolicy policy{.ttl = std::chrono::seconds(1)};
    FileCacheStore store(temp.path.string(), policy);

    auto key = make_key("expired", "1.0");
    CacheEntry entry;
    set_data(entry, {0x01});
    entry.content_type = "application/octet-stream";
    entry.created_unix_millis = 1;

    REQUIRE(store.put(key, entry).ok());
    REQUIRE_FALSE(store.exists(key));
    auto result = store.get(key);
    REQUIRE(result.is_error());
    REQUIRE(result.status().code() == ErrorCode::kFileNotFound);
}

TEST_CASE("FileCacheStore: max_bytes policy rejects oversized entries", "[cache]") {
    TempCacheRoot temp;
    CachePolicy policy;
    policy.max_bytes = 4;
    FileCacheStore store(temp.path.string(), policy);

    auto key = make_key("too-big", "1.0");
    CacheEntry entry;
    set_data(entry, {0, 1, 2, 3, 4});
    entry.content_type = "application/octet-stream";

    auto status = store.put(key, entry);
    REQUIRE(status.is_error());
    REQUIRE(status.code() == ErrorCode::kResourceExhausted);
    REQUIRE_FALSE(store.exists(key));
}

TEST_CASE("FileCacheStore: max_entries policy evicts oldest entry after limit", "[cache]") {
    TempCacheRoot temp;
    CachePolicy policy;
    policy.max_entries = 1;
    FileCacheStore store(temp.path.string(), policy);

    auto first = make_key("first", "1.0");
    auto second = make_key("second", "1.0");
    REQUIRE(store.put(first, cache_entry({0x01}, "application/octet-stream")).ok());
    std::this_thread::sleep_for(std::chrono::milliseconds(25));

    auto status = store.put(second, cache_entry({0x03}, "application/octet-stream"));
    REQUIRE(status.ok());
    REQUIRE_FALSE(store.exists(first));
    REQUIRE(store.exists(second));
}

TEST_CASE("FileCacheStore: max_bytes policy evicts oldest entries by total size", "[cache]") {
    TempCacheRoot temp;
    CachePolicy policy;
    policy.max_bytes = 300;
    FileCacheStore store(temp.path.string(), policy);

    auto first = make_key("bytes-first", "1.0");
    auto second = make_key("bytes-second", "1.0");

    CacheEntry first_entry;
    first_entry.data.assign(120, 0x01);
    CacheEntry second_entry;
    second_entry.data.assign(120, 0x02);

    REQUIRE(store.put(first, first_entry).ok());
    std::this_thread::sleep_for(std::chrono::milliseconds(25));
    REQUIRE(store.put(second, second_entry).ok());

    REQUIRE_FALSE(store.exists(first));
    REQUIRE(store.exists(second));
}

TEST_CASE("FileCacheStore: refresh_on_hit protects recently used entry from eviction", "[cache]") {
    TempCacheRoot temp;
    CachePolicy policy;
    policy.max_entries = 2;
    policy.refresh_on_hit = true;
    FileCacheStore store(temp.path.string(), policy);

    auto first = make_key("lru-first", "1.0");
    auto second = make_key("lru-second", "1.0");
    auto third = make_key("lru-third", "1.0");

    REQUIRE(store.put(first, cache_entry({0x01}, "")).ok());
    std::this_thread::sleep_for(std::chrono::milliseconds(25));
    REQUIRE(store.put(second, cache_entry({0x02}, "")).ok());
    std::this_thread::sleep_for(std::chrono::milliseconds(25));
    REQUIRE(store.get(first).ok());
    std::this_thread::sleep_for(std::chrono::milliseconds(25));
    REQUIRE(store.put(third, cache_entry({0x03}, "")).ok());

    REQUIRE(store.exists(first));
    REQUIRE_FALSE(store.exists(second));
    REQUIRE(store.exists(third));
}

TEST_CASE("FileCacheStore: 二进制数据往返（包含零字节）", "[cache]") {
    TempCacheRoot temp;
    FileCacheStore store(temp.path.string());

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
}

TEST_CASE("FileCacheStore: concurrent put and get does not corrupt an entry", "[cache]") {
    TempCacheRoot temp;
    FileCacheStore store(temp.path.string());
    const auto key = make_key("concurrent", "1.0");
    std::atomic<bool> ok{true};
    std::vector<std::thread> threads;

    for (int i = 0; i < 8; ++i) {
        threads.emplace_back([&, i]() {
            for (int round = 0; round < 20; ++round) {
                CacheEntry entry;
                set_data(entry, {
                                    static_cast<std::uint8_t>(i),
                                    static_cast<std::uint8_t>(round),
                                    static_cast<std::uint8_t>(i + round),
                                });
                entry.content_type = "application/octet-stream";
                entry.producer = "thread-" + std::to_string(i);
                if (store.put(key, entry).is_error()) ok.store(false);

                auto result = store.get(key);
                if (result.is_error() || result.value().data.empty()) ok.store(false);
            }
        });
    }
    for (auto& thread : threads) thread.join();

    REQUIRE(ok.load());
    REQUIRE(store.exists(key));
    REQUIRE(store.get(key).ok());
}

TEST_CASE("FileCacheStore: corrupted cache does not count as exists", "[cache]") {
    TempCacheRoot temp;
    FileCacheStore store(temp.path.string());

    auto key = make_key("corrupt", "1.0");
    REQUIRE(store.put(key, cache_entry({0x10, 0x20, 0x30}, "application/octet-stream")).ok());
    const auto cache_file = only_cache_file(temp.path);
    REQUIRE_FALSE(cache_file.empty());

    {
        std::fstream file(cache_file, std::ios::binary | std::ios::in | std::ios::out);
        REQUIRE(file.good());
        file.seekp(-1, std::ios::end);
        const char corrupt = static_cast<char>(0x7F);
        file.write(&corrupt, 1);
    }

    REQUIRE_FALSE(store.exists(key));
    auto result = store.get(key);
    REQUIRE(result.is_error());
    REQUIRE(result.status().code() == ErrorCode::kCacheCorrupt);
}

TEST_CASE("FileCacheStore: truncated cache is reported as corrupt", "[cache]") {
    TempCacheRoot temp;
    FileCacheStore store(temp.path.string());

    auto key = make_key("truncated", "1.0");
    REQUIRE(store.put(key, cache_entry({0x01, 0x02}, "application/octet-stream")).ok());
    const auto cache_file = only_cache_file(temp.path);
    REQUIRE_FALSE(cache_file.empty());

    {
        std::ofstream file(cache_file, std::ios::binary | std::ios::trunc);
        file << "OOC";
    }

    REQUIRE_FALSE(store.exists(key));
    auto result = store.get(key);
    REQUIRE(result.is_error());
    REQUIRE(result.status().code() == ErrorCode::kCacheCorrupt);
}

TEST_CASE("FileCacheStore: node name path traversal is sanitized", "[cache]") {
    TempCacheRoot temp;
    FileCacheStore store(temp.path.string());

    auto key = make_key("../outside", "1.0");
    REQUIRE(store.put(key, cache_entry({0x01}, "application/octet-stream")).ok());
    REQUIRE(store.exists(key));

    const auto sibling = temp.path.parent_path() / "outside";
    REQUIRE_FALSE(std::filesystem::exists(sibling));
}

TEST_CASE("FileCacheStore TTL arithmetic handles maximum durations and future stamps",
          "[cache][defensive]") {
    TempCacheRoot temp;
    FileCacheStore store(temp.path.string(), CachePolicy{.ttl = std::chrono::seconds::max()});
    auto entry = cache_entry({0x41}, "application/octet-stream");
    entry.created_unix_millis = 1;
    const auto ancient = make_key("maximum-ttl", "1.0");
    REQUIRE(store.put(ancient, entry).ok());
    REQUIRE(store.get(ancient).ok());
    entry.created_unix_millis = std::numeric_limits<std::int64_t>::max();
    const auto future = make_key("future-stamp", "1.0");
    REQUIRE(store.put(future, entry).ok());
    REQUIRE(store.get(future).ok());
}

TEST_CASE("Cache reads reject oversized sparse files before allocating payload",
          "[cache][performance]") {
    TempCacheRoot root;
    CachePolicy policy;
    policy.max_entry_bytes = 1024;
    FileCacheStore store(root.path.string(), policy);
    auto key = make_key("huge", "1");
    CacheEntry entry;
    entry.data = {1};
    REQUIRE(store.put(key, entry).ok());
    for (const auto& file : std::filesystem::recursive_directory_iterator(root.path)) {
        if (file.path().extension() == ".cache")
            std::filesystem::resize_file(file.path(), 16ULL * 1024ULL * 1024ULL * 1024ULL);
    }
    auto result = store.get(key);
    REQUIRE_FALSE(result.ok());
    REQUIRE(result.status().code() == ErrorCode::kResourceExhausted);
}

TEST_CASE("Concurrent distinct cache writes retain complete entries within capacity",
          "[cache][performance]") {
    TempCacheRoot temp;
    CachePolicy policy;
    policy.max_entries = 4;
    policy.max_bytes = 1024 * 1024;
    FileCacheStore store(temp.path.string(), policy);
    std::atomic<bool> success{true};
    std::vector<std::thread> writers;
    for (int i = 0; i < 4; ++i) {
        writers.emplace_back([&, i] {
            CacheEntry entry;
            entry.data.assign(32768, static_cast<std::uint8_t>(i));
            const auto key = make_key("parallel" + std::to_string(i), "1.0");
            if (!store.put(key, entry).ok()) success = false;
            const auto read = store.get(key);
            if (!read.ok() || read.value().data != entry.data) success = false;
        });
    }
    for (auto& writer : writers) writer.join();
    REQUIRE(success.load());
    std::size_t count = 0;
    std::uintmax_t bytes = 0;
    for (const auto& file : std::filesystem::recursive_directory_iterator(temp.path)) {
        if (file.path().extension() == ".cache") {
            ++count;
            bytes += file.file_size();
        }
    }
    REQUIRE(count == 4);
    REQUIRE(bytes <= policy.max_bytes);
}
