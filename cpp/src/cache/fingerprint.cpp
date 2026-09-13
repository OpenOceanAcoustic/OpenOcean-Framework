/// @file fingerprint.cpp
/// @brief FingerprintBuilder 实现 — 字段排序 canonicalization。
///
/// P0 修复：
///   1. 所有参数按键字典序排序后喂入 HashBuilder。
///   2. 每个字段添加类型前缀和分隔符，防止拼接碰撞。
///   3. 整数以大端序写入，双精度浮点规范化后写入。

#include "openocean/cache/fingerprint.hpp"
#include "openocean/hashing/hash_builder.hpp"

#include <nlohmann/json.hpp>

#define XXH_INLINE_ALL
#include "xxhash.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <iomanip>
#include <limits>
#include <sstream>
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

Status invalid_fingerprint_input(std::string message,
                                 std::string field_path,
                                 std::string suggestion) {
    return Status::Error(ErrorCode::kInvalidArgument,
                         std::move(message),
                         "cache",
                         {},
                         {},
                         std::move(field_path),
                         std::move(suggestion));
}

std::string hex_u64(std::uint64_t value) {
    std::ostringstream out;
    out << std::hex << std::setw(16) << std::setfill('0') << value;
    return out.str();
}

Status append_canonical_json(const nlohmann::json& value,
                             std::string field_path,
                             std::string& out) {
    if (value.is_null()) {
        out += "n;";
        return Status::Ok();
    }
    if (value.is_boolean()) {
        out += value.get<bool>() ? "b:true;" : "b:false;";
        return Status::Ok();
    }
    if (value.is_number_integer()) {
        out += "i:" + std::to_string(value.get<std::int64_t>()) + ';';
        return Status::Ok();
    }
    if (value.is_number_unsigned()) {
        out += "u:" + std::to_string(value.get<std::uint64_t>()) + ';';
        return Status::Ok();
    }
    if (value.is_number_float()) {
        const double number = value.get<double>();
        if (!std::isfinite(number)) {
            return invalid_fingerprint_input("JSON float must be finite",
                                             std::move(field_path),
                                             "Reject NaN and Infinity before creating cache fingerprints.");
        }
        double normalized = number == 0.0 ? 0.0 : number;
        std::uint64_t bits = 0;
        std::memcpy(&bits, &normalized, sizeof(bits));
        out += "f:" + hex_u64(bits) + ';';
        return Status::Ok();
    }
    if (value.is_string()) {
        const auto text = value.get<std::string>();
        out += "s:" + std::to_string(text.size()) + ':';
        out += text;
        out += ';';
        return Status::Ok();
    }
    if (value.is_array()) {
        out += "a:" + std::to_string(value.size()) + '[';
        for (std::size_t i = 0; i < value.size(); ++i) {
            auto status = append_canonical_json(value[i],
                                                field_path + '[' + std::to_string(i) + ']',
                                                out);
            if (!status.ok()) return status;
        }
        out += "];";
        return Status::Ok();
    }
    if (value.is_object()) {
        std::vector<std::string> keys;
        keys.reserve(value.size());
        for (auto it = value.begin(); it != value.end(); ++it) keys.push_back(it.key());
        std::sort(keys.begin(), keys.end());

        out += "o:" + std::to_string(keys.size()) + '{';
        for (const auto& key : keys) {
            out += "k:" + std::to_string(key.size()) + ':';
            out += key;
            out += '=';
            auto status = append_canonical_json(value.at(key), std::string(field_path).append(".").append(key), out);
            if (!status.ok()) return status;
        }
        out += "};";
        return Status::Ok();
    }
    return invalid_fingerprint_input("unsupported JSON value for cache fingerprint",
                                     std::move(field_path),
                                     "Use null, bool, string, number, array, or object values.");
}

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
    auto h2 = XXH64(data, size_bytes, 0x4152524159212100ULL);  // seed="ARRAY!!"
    std::memcpy(blob_hash.bytes.data() + sizeof(h), &h2, sizeof(h2));
    auto h3 = XXH64(data, size_bytes, 0x4F50454E4F434800ULL);  // seed="OPENOCH"
    std::memcpy(blob_hash.bytes.data() + sizeof(h) * 2, &h3, sizeof(h3));
    auto h4 = XXH64(data, size_bytes, 0x4D31304341434845ULL);  // seed="M10CACHE"
    std::memcpy(blob_hash.bytes.data() + sizeof(h) * 3, &h4, sizeof(h4));
    binary_blobs_.push_back(blob_hash);
}

Status FingerprintBuilder::feed_json(const std::string& domain, const nlohmann::json& value) {
    if (domain.empty()) {
        return invalid_fingerprint_input("JSON fingerprint domain is empty",
                                         "json.domain",
                                         "Use a stable non-empty domain name for JSON payload fingerprints.");
    }
    std::string canonical;
    auto status = append_canonical_json(value, "json." + domain, canonical);
    if (!status.ok()) return status;
    feed_param("json:" + domain, canonical);
    return Status::Ok();
}

Status FingerprintBuilder::validate() const {
    for (const auto& [key, param] : params_) {
        if (key.empty()) {
            return invalid_fingerprint_input("fingerprint parameter key is empty",
                                             "params",
                                             "Use stable non-empty parameter names.");
        }
        if (param.kind == ParamKind::kDouble) {
            const auto value = std::get<double>(param.value);
            if (!std::isfinite(value)) {
                return invalid_fingerprint_input("fingerprint double parameter must be finite",
                                                 "params." + key,
                                                 "Reject NaN and Infinity before creating cache fingerprints.");
            }
        }
    }
    for (const auto& [name, version] : plugin_versions_) {
        if (name.empty() || version.empty()) {
            return invalid_fingerprint_input("plugin version entry must have name and version",
                                             "plugin_versions." + name,
                                             "Declare stable plugin name and version before caching.");
        }
    }
    for (const auto& [name, version] : schema_versions_) {
        if (name.empty() || version <= 0) {
            return invalid_fingerprint_input("schema version entry must have name and positive version",
                                             "schema_versions." + name,
                                             "Declare stable schema name and positive contract version.");
        }
    }
    for (const auto& [key, value] : environment_) {
        if (key.empty() || value.empty()) {
            return invalid_fingerprint_input("environment fingerprint entry must have key and value",
                                             "environment." + key,
                                             "Use stable non-empty environment keys and values.");
        }
    }
    return Status::Ok();
}

// ---------------------------------------------------------------------------
// feed_sorted_params — 按键字典序排序后喂入
// ---------------------------------------------------------------------------

void FingerprintBuilder::feed_sorted_params(hashing::HashBuilder& builder) const {
    // 1. 参数键值对（按 key 排序，std::map 已自动排序）
    for (const auto& [key, param] : params_) {
        // 写入 key + 分隔符
        builder.update_canonical_u64(key.size());
        builder.update(key.data(), key.size());
        builder.update(&kSepKeyValue, 1);
        builder.update(&kSepAfterKey, 1);

        // 写入 value（类型标签 + 值 + 分隔符）
        switch (param.kind) {
        case ParamKind::kString: {
            const auto& s = std::get<std::string>(param.value);
            builder.update(&kTagString, 1);
            builder.update_canonical_u64(s.size());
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
        builder.update_canonical_u64(name.size());
        builder.update(name.data(), name.size());
        builder.update(&kSepAfterKey, 1);
        builder.update_canonical_u64(version.size());
        builder.update(version.data(), version.size());
        builder.update(&kSepAfterVal, 1);
    }

    // 3. Schema 版本（按名称排序）
    for (const auto& [name, version] : schema_versions_) {
        builder.update(&kSepSchema, 1);
        builder.update_canonical_u64(name.size());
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
        builder.update_canonical_u64(key.size());
        builder.update(key.data(), key.size());
        builder.update(&kSepAfterKey, 1);
        builder.update_canonical_u64(val.size());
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

Fingerprint FingerprintBuilder::finalize() const {
    hashing::HashBuilder builder;
    builder.update(kFingerprintIdentityVersion);
    feed_sorted_params(builder);
    return Fingerprint{builder.finalize()};
}

Result<Fingerprint> FingerprintBuilder::finalize_checked() const {
    auto status = validate();
    if (!status.ok()) return Result<Fingerprint>::Error(std::move(status));
    return Result<Fingerprint>::Ok(finalize());
}

}  // namespace cache
}  // namespace openocean
