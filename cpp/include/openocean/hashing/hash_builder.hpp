#pragma once
/// @file hash_builder.hpp
/// @brief HashBuilder — 增量哈希构建器。
///
/// 设计原则（来自基础设施设计评审 §11）：
///   - 缓存指纹必须包含：输入参数 + 上游输出摘要 + 插件版本 + Schema 版本 + 环境摘要。
///   - 字段顺序不应影响语义指纹（JSON canonicalization 在 FingerprintBuilder 层处理）。
///   - 浮点摘要策略必须明确（直接摘要浮点二进制表示）。
///
/// MVP 实现：使用 std::hash 组合 + 手动雪崩混合。
///   后续可替换为 xxHash 或 BLAKE3，接口不变。

#include "digest.hpp"

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace openocean {
namespace hashing {

/// @brief 增量式哈希构建器。
///
/// 使用方式：
/// @code
///   HashBuilder hb;
///   hb.update("hello");
///   hb.update(42);
///   hb.update(some_buffer, buf_size);
///   Digest d = hb.finalize();
/// @endcode
///
/// 线程安全：非线程安全（单线程使用，或外部加锁）。
class HashBuilder {
public:
    HashBuilder() = default;

    /// @brief 喂入字符串数据。
    void update(std::string_view data);

    /// @brief 喂入原始字节。
    void update(const void* data, std::size_t size_bytes);

    /// @brief 喂入整数值（用于将字段 ID、枚举等纳入摘要）。
    void update(std::uint64_t value);

    /// @brief 喂入浮点值（直接摘要二进制表示）。
    void update(double value);

    /// @brief 完成构建，返回 256 位摘要。
    /// 调用后 HashBuilder 重置为初始状态，可复用。
    [[nodiscard]] Digest finalize();

    /// @brief 重置为初始状态。
    void reset();

private:
    std::uint64_t a_ = 0x9ae16a3b2f90404fULL;
    std::uint64_t b_ = 0x9ae16a3b2f90404fULL;
    std::uint64_t c_ = 0x9ae16a3b2f90404fULL;
    std::uint64_t d_ = 0x9ae16a3b2f90404fULL;
    std::uint64_t length_ = 0;  ///< 累计输入字节数

    /// @brief 内部混合函数（基于 xxHash64 的雪崩混合）。
    static std::uint64_t mix(std::uint64_t h, std::uint64_t v);

    /// @brief 处理一个 8 字节块。
    void process_block(std::uint64_t block);
};

}  // namespace hashing
}  // namespace openocean
