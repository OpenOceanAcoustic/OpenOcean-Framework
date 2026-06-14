#pragma once
/// @file fingerprint.hpp
/// @brief Fingerprint 和 FingerprintBuilder — 缓存指纹系统。
///
/// 设计原则（来自基础设施设计评审 §11）：
///   - 缓存指纹必须包含：输入参数 + 上游输出摘要 + 插件版本 + Schema 版本 + 环境摘要。
///   - 任何影响结果语义的因素都必须进入指纹。
///   - 字段顺序不应影响语义指纹（通过 JSON canonicalization）。
///   - 浮点摘要策略：直接摘要浮点二进制表示。

#include "openocean/hashing/digest.hpp"
#include "openocean/hashing/hash_builder.hpp"

#include <string>
#include <string_view>

namespace openocean {
namespace cache {

/// @brief 缓存指纹（256 位摘要的强类型包装）。
///
/// 不同于 Digest，Fingerprint 是语义级别的：表示"特定输入 + 特定插件 + 特定环境的执行结果"。
struct Fingerprint {
    hashing::Digest digest;

    [[nodiscard]] bool operator==(const Fingerprint& rhs) const noexcept {
        return digest == rhs.digest;
    }
    [[nodiscard]] bool operator!=(const Fingerprint& rhs) const noexcept {
        return !(*this == rhs);
    }
    [[nodiscard]] std::string to_hex() const { return digest.to_hex(); }
    [[nodiscard]] std::string short_hex() const { return digest.short_hex(); }
};

/// @brief 构建 Fingerprint 的增量构建器。
///
/// 使用方式：
/// @code
///   FingerprintBuilder fb;
///   fb.feed_input_param("frequency", 1000.0);
///   fb.feed_plugin_version("bellhop", "1.2.3");
///   fb.feed_schema_version("SoundSpeedProfile", 2);
///   fb.feed_upstream_digest(upstream_digest);
///   Fingerprint fp = fb.finalize();
/// @endcode
class FingerprintBuilder {
public:
    FingerprintBuilder() = default;

    /// @brief 喂入输入参数（字符串值）。
    void feed_input_param(const std::string& key, const std::string& value);

    /// @brief 喂入输入参数（浮点值）。
    void feed_input_param(const std::string& key, double value);

    /// @brief 喂入输入参数（整数值）。
    void feed_input_param(const std::string& key, std::int64_t value);

    /// @brief 喂入插件版本信息。
    void feed_plugin_version(const std::string& plugin_name, const std::string& version);

    /// @brief 喂入 Schema 版本。
    void feed_schema_version(const std::string& schema_name, int version);

    /// @brief 喂入上游输出的摘要。
    void feed_upstream_digest(const hashing::Digest& upstream);

    /// @brief 完成构建。
    [[nodiscard]] Fingerprint finalize();

private:
    hashing::HashBuilder builder_;
};

}  // namespace cache
}  // namespace openocean
