#pragma once
/// @file arena.hpp
/// @brief Arena — 线性 Arena 分配器。
///
/// 适合一次 Run 内的临时大缓冲分配：所有分配聚集在一段连续内存中，
/// Run 结束后一次性整体释放（调用 reset()），无需逐个释放。
///
/// 不支持释放单个分配（这是 Arena 的本质特征：极简、极快）。

#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <vector>

#include "allocation_stats.hpp"
#include "buffer.hpp"

namespace openocean {
namespace memory {

/// @brief 线性 Arena 分配器。
///
/// 线程安全：可使用互斥锁保护（通过 use_mutex 参数控制）。
/// 对齐：每次分配保证 alignof(std::max_align_t) 对齐（默认 16 字节）。
///
/// 使用示例：
/// @code
///   Arena arena(1024 * 1024);  // 1 MB
///   auto buf = arena.allocate(4096, 64);  // 分配 4KB，64字节对齐
///   // ... 使用 buf ...
///   arena.reset();  // 一次性释放全部
/// @endcode
class Arena {
public:
    /// @brief 构造 Arena。
    /// @param block_size 底层内存块大小（默认 64KB），超过此大小的分配会单独分配大块。
    explicit Arena(std::size_t block_size = 64 * 1024);

    ~Arena();

    Arena(const Arena&) = delete;
    Arena& operator=(const Arena&) = delete;
    Arena(Arena&&) noexcept;
    Arena& operator=(Arena&&) noexcept;

    /// @brief 分配对齐内存。
    /// @param bytes 需要的字节数。
    /// @param alignment 对齐要求（必须是 2 的幂）。
    /// @return BufferView 指向分配的内存。当 Arena 内存不足时返回空视图。
    [[nodiscard]] BufferView allocate(std::size_t bytes, std::size_t alignment = 16);

    /// @brief 获取统计信息。
    [[nodiscard]] AllocationStats stats() const noexcept;

    /// @brief 获取当前用量。
    [[nodiscard]] std::size_t used_bytes() const noexcept { return used_; }

    /// @brief 一次性释放所有分配（保留底层内存块以供复用）。
    void reset() noexcept;

private:
    std::size_t block_size_;
    std::size_t used_ = 0;
    std::size_t peak_ = 0;
    std::size_t total_allocs_ = 0;

    // 底层内存块列表
    std::vector<std::unique_ptr<char[]>> blocks_;
    std::size_t current_offset_ = 0;  ///< 当前活跃块的偏移

    // 大对象单独分配列表（超出 block_size 的分配）
    std::vector<std::unique_ptr<char[]>> large_blocks_;

    mutable std::mutex mutex_;
};

}  // namespace memory
}  // namespace openocean
