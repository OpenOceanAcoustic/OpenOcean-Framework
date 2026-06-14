#pragma once
/// @file hash_builder.hpp
/// @brief HashBuilder — 基于 xxHash 的增量哈希构建器。
///
/// 后端：xxHash (https://github.com/Cyan4973/xxHash, BSD 协议)
///   - 业界验证的哈希算法（Google/Redis/Facebook 使用）
///   - >10 GB/s 吞吐，碰撞率 2^-64（单路）→ 2^-256（4 路并行）
///   - header-only 模式（XXH_INLINE_ALL），零链接依赖
///
/// 设计原则（来自基础设施设计评审 §11）：
///   - 4 路并行 XXH64 → 256 位摘要（用于缓存指纹）
///   - 增量更新：支持分批喂入数据
///   - 字段顺序：由 FingerprintBuilder 层保证（JSON canonicalization）
///   - 浮点摘要：直接摘要二进制表示

#include "digest.hpp"

#include <cstddef>
#include <cstdint>
#include <string_view>

namespace openocean {
namespace hashing {

/// @brief 基于 xxHash 的增量哈希构建器（4 路并行 XXH64 → 256 位）。
///
/// 使用方式：
/// @code
///   HashBuilder hb;
///   hb.update("hello");
///   hb.update(42);
///   hb.update(buf, size);
///   Digest d = hb.finalize();  // 256-bit
/// @endcode
///
/// 线程安全：非线程安全（单线程使用）。
class HashBuilder {
public:
    HashBuilder();
    ~HashBuilder();

    // 禁止拷贝（持有 xxHash 状态指针）
    HashBuilder(const HashBuilder&) = delete;
    HashBuilder& operator=(const HashBuilder&) = delete;

    // 允许移动
    HashBuilder(HashBuilder&& other) noexcept;
    HashBuilder& operator=(HashBuilder&& other) noexcept;

    /// @brief 喂入字符串数据。
    void update(std::string_view data) {
        update(data.data(), data.size());
    }

    /// @brief 喂入原始字节。
    void update(const void* data, std::size_t size_bytes);

    /// @brief 喂入整数值。
    void update(std::uint64_t value);

    /// @brief 喂入浮点值（直接摘要二进制表示）。
    void update(double value);

    /// @brief 完成构建，返回 256 位摘要。调用后自动重置。
    [[nodiscard]] Digest finalize();

    /// @brief 重置为初始状态（可复用）。
    void reset();

private:
    /// @brief 4 路 XXH64 状态指针（每路不同 seed）。
    /// 使用 void* 避免在头文件暴露 xxHash 类型。
    void* states_[4];
    bool initialized_ = false;

    /// @brief 初始化 4 路状态（延迟到首次 update 调用）。
    void ensure_initialized();
};

}  // namespace hashing
}  // namespace openocean
