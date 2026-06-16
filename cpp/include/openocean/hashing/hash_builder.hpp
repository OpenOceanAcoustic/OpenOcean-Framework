#pragma once
/// @file hash_builder.hpp
/// @brief HashBuilder — 基于 xxHash 的增量哈希构建器（跨平台语义可复现）。
///
/// 后端：xxHash (https://github.com/Cyan4973/xxHash, BSD 协议)
///
/// 设计原则（P0 修复后）：
///   - 4 路并行 XXH64 → 256 位摘要（用于缓存指纹）
///   - 增量更新：支持分批喂入数据
///   - 跨平台可复现：整数/浮点以规范字节序喂入
///   - update_canonical_u64(): 大端序（网络字节序）写入
///   - update_canonical_f64(): 规范化双精度（+0.0/−0.0统一为正零，NaN统一为特定模式）

#include "digest.hpp"

#include <cstddef>
#include <cstdint>
#include <string_view>

namespace openocean {
namespace hashing {

class HashBuilder {
public:
    HashBuilder();
    ~HashBuilder();

    // 禁止拷贝
    HashBuilder(const HashBuilder&) = delete;
    HashBuilder& operator=(const HashBuilder&) = delete;

    // 允许移动
    HashBuilder(HashBuilder&& other) noexcept;
    HashBuilder& operator=(HashBuilder&& other) noexcept;

    /// @brief 喂入字符串数据。
    void update(std::string_view data) {
        update(data.data(), data.size());
    }

    /// @brief 喂入原始字节（调用方保证跨平台一致性）。
    void update(const void* data, std::size_t size_bytes);

    /// @brief 喂入无符号64位整数（大端序，跨平台规范）。
    void update_canonical_u64(std::uint64_t value);

    /// @brief 喂入双精度浮点（规范化：+0.0/−0.0→正零，NaN→规范 NaN 模式）。
    void update_canonical_f64(double value);

    /// @brief 完成构建，返回 256 位摘要。调用后自动重置。
    [[nodiscard]] Digest finalize();

    /// @brief 重置为初始状态（可复用）。
    void reset();

private:
    void* states_[4];
    bool initialized_ = false;

    void ensure_initialized();

    /// @brief 将 std::uint64_t 转换为大端序字节数组。
    static void u64_to_be(std::uint64_t value, std::uint8_t out[8]);
};

}  // namespace hashing
}  // namespace openocean
