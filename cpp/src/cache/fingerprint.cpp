/// @file fingerprint.cpp
/// @brief FingerprintBuilder 实现 — 字段排序 canonicalization。
///
/// P0 修复：
///   1. 所有参数按键字典序排序后喂入 HashBuilder。
///   2. 每个字段添加类型前缀和分隔符，防止拼接碰撞。
///   3. 整数以大端序写入，双精度浮点规范化后写入。

#include "openocean/cache/fingerprint.hpp"
#include "openocean/hashing/hash_builder.hpp"

#define XXH_INLINE_ALL
#include "xxhash.h"

#include <cstdint>
#include <cstring>
#include <limits>
#include <string>
#include <vector>

namespace openocean {
namespace cache {

// ---------------------------------------------------------------------------
// 分隔符 & 域标签（防止注入拼接碰撞）
//
// 分隔符选择 0xFF 01–0x07 确保不与 UTF-8 / 可打印 ASCII 冲突。
// 例如: key="ab", value="c"  → "ab" + 0xFF01 + "c" + 0xFF02
//       key="a",  value="bc" → "a"  + 0xFF01 + "bc"+ 0xFF02
// 二者哈希不同，不会碰撞。
// ---------------------------------------------------------------------------
static constexpr std::uint8_t kSepKeyValue  = 0xFF;
static constexpr std::uint8_t kSepAfterKey  = 0x01;
static constexpr std::uint8_t kSepAfterVal  = 0x02;
static constexpr std::uint8_t kSepPlugin    = 0x03;
static constexpr std::uint8_t kSepSchema    = 0x04;
static constexpr std::uint8_t kSepUpstream  = 0x05;
static constexpr std::uint8_t kTagString    = 0x10;
static constexpr std::uint8_t kTagInt64     = 0x11;
static constexpr std::uint8_t kTagDouble    = 0x12;
static constexpr std::uint8_t kTagDigest    = 0x13;

// ---------------------------------------------------------------------------
// feed_param 系列 — 仅存储，不计算哈希
// ---------------------------------------------------------------------------

void FingerprintBuilder::feed_param(const std::string& key,
                                    const std::string& value) {
    params_[key] = TypedParam{ParamKind::kString, value};
}

void FingerprintBuilder::feed_param(const std::string& key, double value) {
    params_[key] = TypedParam{ParamKind::kDouble, value};
}

void FingerprintBuilder::feed_param(const std::string& key, std::int64_t value) {
    params_[key] = TypedParam{ParamKind::kInt64, value};
}

void FingerprintBuilder::feed_plugin_version(const std::string& plugin_name,
                                             const std::string& version) {
    plugin_versions_[plugin_name] = version;
}

void FingerprintBuilder::feed_schema_version(const std::string& schema_name,
                                             int version) {
    schema_versions_[schema_name] = version;
}

void FingerprintBuilder::feed_upstream_digest(const hashing::Digest& upstream) {
    upstream_digests_.push_back(upstream);
}

void FingerprintBuilder::feed_environment(const std::string& key,
                                           const std::string& value) {
    environment_[key] = value;
}

void FingerprintBuilder::feed_binary_blob(const void* data, std::size_t size_bytes) {
    // 使用 XXH64 快速摘要大块二进制，嵌入为 Digest
    hashing::Digest blob_hash{};
    auto h = XXH64(data, size_bytes, 0x42494E4152592100ULL);  // seed="BINARY!"
    std::memcpy(blob_hash.bytes.data(), &h, sizeof(h));
    binary_blobs_.push_back(blob_hash);
}

// ---------------------------------------------------------------------------
// feed_sorted_params — 按键字典序排序后喂入
// ---------------------------------------------------------------------------

void FingerprintBuilder::feed_sorted_params(hashing::HashBuilder& builder) const {
    // 1. 参数键值对（按 key 排序，std::map 已自动排序）
    for (const auto& [key, param] : params_) {
        // 写入 key + 分隔符
        builder.update(key.data(), key.size());
        builder.update(&kSepKeyValue, 1);
        builder.update(&kSepAfterKey, 1);

        // 写入 value（类型标签 + 值 + 分隔符）
        switch (param.kind) {
        case ParamKind::kString: {
            const auto& s = std::get<std::string>(param.value);
            builder.update(&kTagString, 1);
            builder.update(s.data(), s.size());
            break;
        }
        case ParamKind::kInt64: {
            auto v = std::get<std::int64_t>(param.value);
            builder.update(&kTagInt64, 1);
            builder.update_canonical_u64(static_cast<std::uint64_t>(v));
            break;
        }
        case ParamKind::kDouble: {
            auto v = std::get<double>(param.value);
            builder.update(&kTagDouble, 1);
            builder.update_canonical_f64(v);
            break;
        }
        case ParamKind::kDigest: {
            auto& d = std::get<hashing::Digest>(param.value);
            builder.update(&kTagDigest, 1);
            builder.update(d.bytes.data(), d.bytes.size());
            break;
        }
        }
        builder.update(&kSepKeyValue, 1);
        builder.update(&kSepAfterVal, 1);
    }

    // 2. 插件版本（按名称排序）
    for (const auto& [name, version] : plugin_versions_) {
        builder.update(&kSepPlugin, 1);
        builder.update(name.data(), name.size());
        builder.update(&kSepAfterKey, 1);
        builder.update(version.data(), version.size());
        builder.update(&kSepAfterVal, 1);
    }

    // 3. Schema 版本（按名称排序）
    for (const auto& [name, version] : schema_versions_) {
        builder.update(&kSepSchema, 1);
        builder.update(name.data(), name.size());
        builder.update(&kSepAfterKey, 1);
        builder.update_canonical_u64(static_cast<std::uint64_t>(version));
        builder.update(&kSepAfterVal, 1);
    }

    // 4. 上游摘要（保持顺序）
    for (const auto& d : upstream_digests_) {
        builder.update(&kSepUpstream, 1);
        builder.update(d.bytes.data(), d.bytes.size());
    }

    // 5. 环境摘要（按键排序）
    static constexpr std::uint8_t kSepEnv = 0x06;
    for (const auto& [key, val] : environment_) {
        builder.update(&kSepEnv, 1);
        builder.update(key.data(), key.size());
        builder.update(&kSepAfterKey, 1);
        builder.update(val.data(), val.size());
        builder.update(&kSepAfterVal, 1);
    }

    // 6. 二进制块摘要
    static constexpr std::uint8_t kSepBinary = 0x07;
    for (const auto& d : binary_blobs_) {
        builder.update(&kSepBinary, 1);
        builder.update(d.bytes.data(), d.bytes.size());
    }
}

Fingerprint FingerprintBuilder::finalize() {
    hashing::HashBuilder builder;
    feed_sorted_params(builder);
    return Fingerprint{builder.finalize()};
}

}  // namespace cache
}  // namespace openocean
