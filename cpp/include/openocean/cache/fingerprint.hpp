#pragma once
/// @file fingerprint.hpp
/// @brief Fingerprint 和 FingerprintBuilder — 语义缓存指纹系统。
///
/// 设计原则（来自基础设施设计评审 §11 + M10 文档第 19 行）：
///   - 缓存指纹必须包含：输入参数 + 上游输出摘要 + 插件版本 + Schema 版本 + 环境摘要。
///   - 任何影响结果语义的因素都必须进入指纹。
///   - **字段顺序不应影响语义指纹**（通过按键排序 canonicalization 实现）。
///   - 字段域分隔符防止注入拼接碰撞（key="ab",v="c" ≠ key="a",v="bc"）。
///   - 整数以大端序（网络字节序）存入，双精度浮点规范化后存入，确保跨平台可复现。
///
/// 使用方式：
/// @code
///   FingerprintBuilder fb;
///   fb.feed_param("frequency", 1000.0);
///   fb.feed_param("sample_count", 50);
///   fb.feed_plugin_version("example.compute", "1.2.3");
///   Fingerprint fp = fb.finalize();
/// @endcode

#include "openocean/base/result.hpp"
#include "openocean/base/status.hpp"
namespace openocean::compiler { struct ExecutionPlan; }
#include "openocean/hashing/digest.hpp"
#include "openocean/hashing/hash_builder.hpp"

#include <nlohmann/json_fwd.hpp>

#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace openocean {
namespace cache {

inline constexpr std::string_view kFingerprintIdentityVersion = "openocean.semantic_identity.v2";

/// @brief 缓存指纹（256 位摘要的强类型包装）。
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

// ---------------------------------------------------------------------------
// FingerprintBuilder — 语义指纹构建器
// ---------------------------------------------------------------------------

/// @brief 构建 Fingerprint 的增量构建器。
///
/// 语义 canonicalization 策略（P0 修复）：
///   1. 所有键值对按 key 字典序排序后喂入 HashBuilder。
///   2. key 后添加分隔符 0xFF 01，value 后添加 0xFF 02，防止拼接碰撞。
///   3. 整数以 big-endian (hton) 存入，双精度浮点规范化后存入。
///
/// 线程安全：非线程安全（单线程使用）。
class FingerprintBuilder {
public:
    FingerprintBuilder() = default;

    /// @brief 喂入字符串参数（键值对，key 用于排序 canon）。
    void feed_param(const std::string& key, const std::string& value);

    /// @brief 喂入双精度浮点参数。
    void feed_param(const std::string& key, double value);

    /// @brief 喂入整数参数。
    void feed_param(const std::string& key, std::int64_t value);

    /// @brief 喂入插件版本信息。
    void feed_plugin_version(const std::string& plugin_name,
                             const std::string& version);

    /// @brief 喂入 Schema 版本。
    void feed_schema_version(const std::string& schema_name, int version);

    /// @brief 喂入上游输出的摘要。
    void feed_upstream_digest(const hashing::Digest& upstream);

    /// @brief 喂入环境摘要键值对（如 OS/compiler/plugin 版本信息）。
    /// 按键排序，确保跨环境可复现。
    void feed_environment(const std::string& key, const std::string& value);

    /// @brief 喂入大块二进制数据（数组/矩阵），使用 XXH64 快速摘要后嵌入。
    void feed_binary_blob(const void* data, std::size_t size_bytes);

    /// @brief 喂入 JSON 值，object 字段按 key 排序 canonicalize。
    [[nodiscard]] Status feed_json(const std::string& domain, const nlohmann::json& value);

    /// @brief 校验所有已喂入的语义字段是否可安全生成缓存指纹。
    [[nodiscard]] Status validate() const;

    /// @brief 完成构建。自动按 key 排序所有参数后计算指纹。
    [[nodiscard]] Fingerprint finalize() const;

    /// @brief 校验成功后完成构建；失败时返回可诊断 Status。
    [[nodiscard]] Result<Fingerprint> finalize_checked() const;

private:
    /// @brief 参数值类型（字符串 / 整数 / 双精度浮点 / 二进制摘要）。
    using ParamValue = std::variant<
        std::string,       // 字符串值
        std::int64_t,      // 整数值
        double,            // 双精度浮点
        hashing::Digest    // 上游摘要
    >;
    enum class ParamKind : std::uint8_t { kString = 0, kInt64 = 1, kDouble = 2, kDigest = 3 };

    /// @brief 带类型标签的参数值。
    struct TypedParam {
        ParamKind kind;
        ParamValue value;
    };

    // 按键排序的参数集合
    std::map<std::string, TypedParam> params_;

    // 插件版本（特殊语义，不参与 key 排序）
    std::map<std::string, std::string> plugin_versions_;

    // Schema 版本（特殊语义）
    std::map<std::string, int> schema_versions_;

    // 上游摘要列表（保持插入顺序）
    std::vector<hashing::Digest> upstream_digests_;

    // 环境摘要（按键排序）
    std::map<std::string, std::string> environment_;

    // 二进制块（用于数组/矩阵快速摘要，XXH64 后嵌入）
    std::vector<hashing::Digest> binary_blobs_;

    /// @brief 将排序后的参数喂入 HashBuilder。
    void feed_sorted_params(hashing::HashBuilder& builder) const;
};

/// @brief 为编译后的 ExecutionPlan 生成语义指纹。
[[nodiscard]] Result<Fingerprint> fingerprint_execution_plan(
    const compiler::ExecutionPlan& plan);

}  // namespace cache
}  // namespace openocean
