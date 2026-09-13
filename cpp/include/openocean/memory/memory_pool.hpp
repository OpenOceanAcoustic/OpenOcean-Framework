#pragma once
/// @file memory_pool.hpp
/// @brief MemoryPool — 基于 mimalloc 的高性能内存池，带预算控制和统计。
///
/// 底层分配器：mimalloc (Microsoft, MIT 协议)
///   - 第 1 层（小对象）：mimalloc 内部的 thread-local heap + free list
///   - 第 2 层（中等对象）：mimalloc page-level allocation
///   - 第 3 层（大对象）：mimalloc segment-level + OS mmap
///
/// 本层额外提供：
///   - MemoryBudget：运行时内存上限控制
///   - AllocationStats：分配/峰值/失败统计
///   - Arena：bump-pointer 线性分配器（Run 级临时数组，整体释放）
///   - Buffer：move-only RAII 缓冲包装
///
/// 使用示例：
/// @code
///   MemoryPool pool(MemoryBudget{.max_bytes = 512 * 1024 * 1024});
///   auto buf = pool.allocate(4096, 64);   // mimalloc 分配 + 预算检查
///   pool.release(std::move(buf));          // 归还
///
///   // Arena 用于一次 Run 内的临时大数组
///   Arena arena(256 * 1024);
///   auto tmp = arena.allocate(65536, 16);
/// @endcode

#include "buffer.hpp"
#include "memory_budget.hpp"
#include "allocation_stats.hpp"

#include <atomic>
#include <cstddef>
#include <mutex>

namespace openocean {
namespace memory {

class MemoryPool {
public:
    // -------------------------------------------------------------------------
    // 构造 / 析构
    // -------------------------------------------------------------------------

    /// @brief 构造 MemoryPool。
    /// @param budget 内存预算（0 表示无限制）。
    explicit MemoryPool(MemoryBudget budget = MemoryBudget{}) noexcept;

    ~MemoryPool() noexcept;

    // 禁止拷贝和移动
    MemoryPool(const MemoryPool&) = delete;
    MemoryPool& operator=(const MemoryPool&) = delete;
    MemoryPool(MemoryPool&&) = delete;
    MemoryPool& operator=(MemoryPool&&) = delete;

    // -------------------------------------------------------------------------
    // 分配 / 释放
    // -------------------------------------------------------------------------

    /// @brief 分配对齐内存（底层调用 mi_malloc_aligned）。
    /// @param bytes 字节数（必须 > 0）。
    /// @param alignment 对齐（必须是 2 的幂，默认 16）。
    /// @return Buffer — 可能为空（超出预算或 OOM）。
    [[nodiscard]] Buffer allocate(std::size_t bytes, std::size_t alignment = 16) noexcept;

    /// @brief 归还 Buffer（底层调用 mi_free）。
    static void release(Buffer&& buffer) noexcept;

    // -------------------------------------------------------------------------
    // 统计
    // -------------------------------------------------------------------------

    /// @brief 获取当前统计快照。
    [[nodiscard]] AllocationStats stats() const noexcept;

    /// @brief 设置内存预算（可运行时动态调整）。
    void set_budget(MemoryBudget budget) noexcept;

    /// @brief 获取当前预算。
    [[nodiscard]] const MemoryBudget& budget() const noexcept { return budget_; }

    /// @brief 重置统计（不影响 mimalloc 内部统计）。
    void reset_stats() noexcept;

private:
    MemoryBudget budget_;
    mutable std::mutex mutex_;

    // 统计（原子变量）
    std::atomic<std::size_t> total_allocated_{0};
    std::atomic<std::size_t> peak_allocated_{0};
    std::atomic<std::size_t> total_allocs_{0};
    std::atomic<std::size_t> total_frees_{0};
    std::atomic<std::size_t> failed_allocs_{0};
};

}  // namespace memory
}  // namespace openocean
