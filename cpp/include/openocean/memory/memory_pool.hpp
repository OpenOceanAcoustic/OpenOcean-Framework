#pragma once
/// @file memory_pool.hpp
/// @brief MemoryPool — 3 层混合内存池（小桶 + 大 Arena + 系统直通）。
///
/// 设计原则（来自基础设施设计评审 §6 + §18）：
///   第 1 层 — 小块固定 bucket（64B / 256B / 1KB / 4KB / 16KB）：
///           频繁小缓冲复用，O(1) 分配释放，每 bucket 独立无锁 freelist。
///   第 2 层 — 大块 Arena（64KB 起）：
///           一次 Run 内的临时数组，Run 结束整体释放。
///   第 3 层 — 直通系统分配（> Arena 容量）：
///           超大对象或不可复用对象，直接走 malloc/free。
///
/// 对齐要求：
///   double（8B） / complex<double>（16B） / SIMD（32/64B） / FFT（16B）
///
/// 线程安全：第 1 层 bucket 用 atomic freelist（无锁），第 2/3 层用 mutex。
///
/// 使用示例：
/// @code
///   MemoryPool pool(MemoryBudget{.max_bytes = 512 * 1024 * 1024});  // 512 MB
///   auto buf = pool.allocate(4096, 64);   // 从第 1 或第 2 层分配
///   // ... use buf ...
///   pool.release(std::move(buf));         // 归还
///   pool.stats();                          // 统计
/// @endcode

#include "buffer.hpp"
#include "memory_budget.hpp"
#include "allocation_stats.hpp"

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <vector>

namespace openocean {
namespace memory {

// =============================================================================
// MemoryPool — 3 层混合分配器
// =============================================================================

/// @brief 高性能 3 层内存池。
///
/// 分配策略：
///   1. 请求 ≤ 16KB → 第 1 层（lock-free bucket freelist）
///   2. 16KB < 请求 ≤ Arena 块大小 → 第 2 层（Arena 线性分配）
///   3. 请求 > Arena 块大小 → 第 3 层（系统 malloc/free）
///
/// 归还策略：
///   - 第 1 层：归还到对应 bucket 的 freelist（无锁 CAS）
///   - 第 2 层：Arena 不支持单块归还（保持 Arena 简洁），
///             归还时仅标记为 freed，实际内存在 Arena::reset() 时回收。
///   - 第 3 层：直接 free
class MemoryPool {
public:
    // -------------------------------------------------------------------------
    // Bucket 大小定义（必须是 2 的幂，覆盖常见分配模式）
    // -------------------------------------------------------------------------

    /// @brief 固定 bucket 尺寸表（字节）。
    /// 覆盖：64B / 256B / 1KB / 4KB / 16KB / 64KB
    static constexpr std::array<std::size_t, 6> kBucketSizes = {
        64,          ///< 极小对象 / 元数据
        256,         ///< 小数组 / 配置
        1024,        ///< 1KB 缓冲
        4096,        ///< 4KB 页面级
        16384,       ///< 16KB FFT 工作区
        65536,       ///< 64KB 大块 — 边界：以上走 Arena
    };

    /// @brief 单个 bucket 的最大容量（对象数）。
    static constexpr std::size_t kMaxPerBucket = 1024;

    /// @brief Arena 默认块大小。
    static constexpr std::size_t kDefaultArenaBlock = 256 * 1024;  // 256 KB

    // -------------------------------------------------------------------------
    // 构造 / 析构
    // -------------------------------------------------------------------------

    /// @brief 构造 MemoryPool。
    /// @param budget 内存预算（0 表示无限制）。
    /// @param arena_block_size Arena 底层块大小。
    explicit MemoryPool(MemoryBudget budget = MemoryBudget{},
                        std::size_t arena_block_size = kDefaultArenaBlock);

    ~MemoryPool();

    // 禁止拷贝和移动（外部持有 Buffer 引用到池内内存）
    MemoryPool(const MemoryPool&) = delete;
    MemoryPool& operator=(const MemoryPool&) = delete;
    MemoryPool(MemoryPool&&) = delete;
    MemoryPool& operator=(MemoryPool&&) = delete;

    // -------------------------------------------------------------------------
    // 分配 / 释放
    // -------------------------------------------------------------------------

    /// @brief 分配对齐内存。
    /// @param bytes 字节数。
    /// @param alignment 对齐（必须是 2 的幂，默认 16）。
    /// @return Buffer（可能为空，如果超出预算或 OOM）。
    [[nodiscard]] Buffer allocate(std::size_t bytes, std::size_t alignment = 16);

    /// @brief 归还 Buffer 到池中。
    /// @note 如果 Buffer 来自第 2 层（Arena），归还时仅记录统计，
    ///       实际内存在 Arena::reset() 时统一回收。
    void release(Buffer&& buffer) noexcept;

    // -------------------------------------------------------------------------
    // Arena 管理（供 RunContext 在 Run 结束时调用）
    // -------------------------------------------------------------------------

    /// @brief 重置所有 Arena（释放第 2 层内存）。
    /// 在一次 Run 结束后调用。
    void reset_arenas() noexcept;

    // -------------------------------------------------------------------------
    // 统计
    // -------------------------------------------------------------------------

    /// @brief 获取当前统计快照。
    [[nodiscard]] AllocationStats stats() const noexcept;

    /// @brief 设置内存预算（可运行时调整）。
    void set_budget(MemoryBudget budget) noexcept;

    /// @brief 获取当前预算。
    [[nodiscard]] const MemoryBudget& budget() const noexcept { return budget_; }

    /// @brief 第 1 层 bucket 命中次数（用于性能分析）。
    [[nodiscard]] std::array<std::uint64_t, 6> bucket_hits() const noexcept;

    /// @brief 第 1 层 bucket 未命中次数。
    [[nodiscard]] std::array<std::uint64_t, 6> bucket_misses() const noexcept;

private:
    // -------------------------------------------------------------------------
    // 第 1 层：Lock-free Bucket Freelist
    // -------------------------------------------------------------------------

    /// @brief 单个 bucket 的 freelist 节点。
    struct alignas(64) FreeNode {  // 缓存行对齐 → 无 false sharing
        FreeNode* next = nullptr;  ///< 指向下一个空闲节点（或 nullptr）
        // 后面跟随 sizeof(T) 字节的用户数据（placement）
    };

    /// @brief 单个 bucket 的无锁 freelist。
    struct alignas(64) Bucket {  // 每个 bucket 独占缓存行
        std::atomic<FreeNode*> head{nullptr};  ///< freelist 头部（CAS 操作）
        std::atomic<std::size_t> count{0};      ///< 当前 freelist 中的节点数
        std::atomic<std::uint64_t> hits{0};     ///< 命中次数
        std::atomic<std::uint64_t> misses{0};   ///< 未命中次数
    };

    /// @brief 确定请求大小属于哪个 bucket。
    /// @return bucket 索引（0-5），或 -1 表示超出 bucket 范围。
    [[nodiscard]] static int bucket_index(std::size_t bytes) noexcept;

    /// @brief 从 bucket freelist 弹出节点（无锁 CAS）。
    [[nodiscard]] FreeNode* bucket_pop(int idx) noexcept;

    /// @brief 将节点归还到 bucket freelist（无锁 CAS）。
    void bucket_push(int idx, FreeNode* node) noexcept;

    /// @brief 分配一个新的 bucket 节点（通过第 2 或第 3 层）。
    [[nodiscard]] FreeNode* bucket_alloc_node(int idx, std::size_t alignment);

    // -------------------------------------------------------------------------
    // 成员变量
    // -------------------------------------------------------------------------

    MemoryBudget budget_;
    std::size_t arena_block_size_;

    // 第 1 层：6 个无锁 bucket
    std::array<Bucket, 6> buckets_;

public:
    // ArenaBlock 公开以支持外部 bump-pointer 辅助函数
    struct ArenaBlock {
        std::unique_ptr<char[]> memory;
        std::size_t size = 0;
        std::size_t used = 0;
    };

private:
    std::vector<ArenaBlock> arena_blocks_;
    std::size_t active_arena_idx_ = 0;

    // 统计（原子变量，lock-free 读取）
    std::atomic<std::size_t> tier1_allocs_{0};
    std::atomic<std::size_t> tier2_allocs_{0};
    std::atomic<std::size_t> tier3_allocs_{0};
    std::atomic<std::size_t> total_allocated_{0};
    std::atomic<std::size_t> peak_allocated_{0};
    std::atomic<std::size_t> failed_allocs_{0};

    mutable std::mutex arena_mutex_;  ///< 保护第 2/3 层操作
};

}  // namespace memory
}  // namespace openocean
