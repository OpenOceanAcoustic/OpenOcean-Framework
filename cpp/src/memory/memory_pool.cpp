#ifdef _WIN32
#include <malloc.h>
#define aligned_alloc(align, size) _aligned_malloc(size, align)
#define aligned_free(ptr) _aligned_free(ptr)
#else
#define aligned_alloc(align, size) aligned_alloc(align, size)
#define aligned_free(ptr) ::free(ptr)
#endif
/// @file memory_pool.cpp
/// @brief MemoryPool 3 层分配器的完整实现。

#include "openocean/memory/memory_pool.hpp"
#include "openocean/base/status.hpp"

#include <cassert>
#include <cstdlib>
#include <cstring>
#include <new>

namespace openocean {
namespace memory {

// =============================================================================
// 构造 / 析构
// =============================================================================

MemoryPool::MemoryPool(MemoryBudget budget, std::size_t arena_block_size)
    : budget_(std::move(budget))
    , arena_block_size_(arena_block_size)
{
    // 预分配第一个 Arena 块（延迟分配，首次 allocate 时触发）
    // 所有 bucket 初始为空 freelist
}

MemoryPool::~MemoryPool() {
    // 第 1 层：清理所有 bucket freelist 节点
    for (int i = 0; i < 6; ++i) {
        auto* node = buckets_[i].head.load(std::memory_order_acquire);
        while (node) {
            auto* next = node->next;
            // bucket 节点从 Arena 或 malloc 分配；直接 free
            aligned_free(node);
            node = next;
        }
    }
    // 第 2 层：Arena 块在 vector 析构时自动释放
    // 第 3 层：直通分配已由 Buffer::reset() 归还
}

// =============================================================================
// 桶索引
// =============================================================================

int MemoryPool::bucket_index(std::size_t bytes) noexcept {
    if (bytes == 0) return -1;
    // 线性查找（6 个桶足够小，无需二分）
    for (int i = 0; i < 6; ++i) {
        if (bytes <= kBucketSizes[i]) return i;
    }
    return -1;  // 超出 bucket 范围 → 走 Arena
}

// =============================================================================
// 第 1 层：无锁 Bucket Freelist
// =============================================================================

MemoryPool::FreeNode* MemoryPool::bucket_pop(int idx) noexcept {
    assert(idx >= 0 && idx < 6);
    auto& bucket = buckets_[idx];
    auto* head = bucket.head.load(std::memory_order_acquire);

    while (head != nullptr) {
        auto* next = head->next;
        // CAS: 如果 head 仍为 head，将其交换为 next
        if (bucket.head.compare_exchange_weak(head, next,
                std::memory_order_release, std::memory_order_acquire)) {
            // 成功弹出
            bucket.count.fetch_sub(1, std::memory_order_relaxed);
            bucket.hits.fetch_add(1, std::memory_order_relaxed);
            return head;  // 调用方负责 placement-new
        }
        // CAS 失败：head 已被其他线程修改，重试
    }
    bucket.misses.fetch_add(1, std::memory_order_relaxed);
    return nullptr;  // freelist 为空
}

void MemoryPool::bucket_push(int idx, FreeNode* node) noexcept {
    assert(idx >= 0 && idx < 6);
    assert(node != nullptr);

    auto& bucket = buckets_[idx];

    // 检查容量上限
    auto current = bucket.count.load(std::memory_order_relaxed);
    if (current >= kMaxPerBucket) {
        // bucket 已满，直接释放
        aligned_free(node);
        return;
    }

    // CAS 循环将 node 推到 freelist 头部
    node->next = bucket.head.load(std::memory_order_acquire);
    while (!bucket.head.compare_exchange_weak(node->next, node,
            std::memory_order_release, std::memory_order_acquire)) {
        // node->next 已被 CAS 更新，重试
    }
    bucket.count.fetch_add(1, std::memory_order_relaxed);
}

MemoryPool::FreeNode* MemoryPool::bucket_alloc_node(int idx, std::size_t alignment) {
    assert(idx >= 0 && idx < 6);
    std::size_t size = kBucketSizes[idx];

    // 计算节点总大小：FreeNode 头部 + size 字节用户区
    std::size_t total = sizeof(FreeNode) + size;
    // 加上对齐填充
    if (alignment > alignof(FreeNode)) {
        total += alignment;
    }

    void* raw = aligned_alloc(alignment, total);
    if (!raw) return nullptr;

    // FreeNode 放在头部
    auto* node = static_cast<FreeNode*>(raw);
    node->next = nullptr;
    return node;
}

// =============================================================================
// 第 2 层：Arena bump-pointer 分配
// =============================================================================

namespace {
    /// @brief 在 Arena 块中分配对齐内存（bump-pointer 算法）。
    /// @return 分配地址，或 nullptr 表示当前块空间不足。
    void* arena_bump_alloc(MemoryPool::ArenaBlock& block,
                           std::size_t bytes, std::size_t alignment) {
        auto base = reinterpret_cast<std::uintptr_t>(block.memory.get());
        std::uintptr_t offset = base + block.used;

        // 对齐到 alignment
        std::uintptr_t aligned = (offset + alignment - 1) & ~(alignment - 1);
        std::uintptr_t end = aligned + bytes;

        if (end > base + block.size) {
            return nullptr;  // 块空间不足
        }

        block.used = end - base;  // 推进 bump pointer
        // 将用户区清零（防御性：避免信息泄漏）
        void* ptr = reinterpret_cast<void*>(aligned);
        std::memset(ptr, 0, bytes);
        return ptr;
    }
}  // namespace

// =============================================================================
// allocate — 主分配入口
// =============================================================================

Buffer MemoryPool::allocate(std::size_t bytes, std::size_t alignment) {
    // --- 防御性检查 ---
    if (bytes == 0) return Buffer{};

    // 对齐必须是 2 的幂
    if ((alignment & (alignment - 1)) != 0) return Buffer{};

    // 内存预算检查
    auto cur = total_allocated_.load(std::memory_order_relaxed);
    if (budget_.max_bytes > 0 && cur + bytes > budget_.max_bytes) {
        failed_allocs_.fetch_add(1, std::memory_order_relaxed);
        return Buffer{};
    }

    // --- 第 1 层：Bucket freelist ---
    int idx = bucket_index(bytes);
    if (idx >= 0) {
        // 尝试从 freelist 获取
        FreeNode* node = bucket_pop(idx);
        if (node) {
            // 用户数据区在 FreeNode 之后
            void* user = reinterpret_cast<char*>(node) + sizeof(FreeNode);

            // 更新统计
            tier1_allocs_.fetch_add(1, std::memory_order_relaxed);
            total_allocated_.fetch_add(bytes, std::memory_order_relaxed);
            auto new_total = total_allocated_.load(std::memory_order_relaxed);
            auto peak = peak_allocated_.load(std::memory_order_relaxed);
            while (new_total > peak &&
                   !peak_allocated_.compare_exchange_weak(peak, new_total,
                           std::memory_order_relaxed));

            // 返回 Buffer，deleter 捕获 idx + pool 指针
            return Buffer(user, kBucketSizes[idx],
                [this, idx, node](void*, std::size_t) noexcept {
                    // 重新放入 freelist
                    this->bucket_push(idx, node);
                    this->total_allocated_.fetch_sub(kBucketSizes[idx],
                        std::memory_order_relaxed);
                });
        }
        // freelist 空 → 需要分配新节点（走第 2/3 层）
    }

    // --- 第 2 层：Arena ---
    if (bytes <= arena_block_size_) {
        std::lock_guard<std::mutex> lock(arena_mutex_);

        // 确保有活跃的 Arena 块
        if (arena_blocks_.empty() ||
            arena_blocks_[active_arena_idx_].used + bytes + alignment >
            arena_blocks_[active_arena_idx_].size) {
            // 分配新块
            ArenaBlock new_block;
            new_block.size = arena_block_size_;
            new_block.memory.reset(
                static_cast<char*>(aligned_alloc(alignof(std::max_align_t),
                                                       arena_block_size_)));
            if (!new_block.memory) {
                failed_allocs_.fetch_add(1, std::memory_order_relaxed);
                return Buffer{};
            }
            new_block.used = 0;
            arena_blocks_.push_back(std::move(new_block));
            active_arena_idx_ = arena_blocks_.size() - 1;
        }

        void* ptr = arena_bump_alloc(arena_blocks_[active_arena_idx_], bytes, alignment);
        if (!ptr) {
            // bump 失败 → 分配新块
            ArenaBlock new_block;
            new_block.size = std::max(arena_block_size_, bytes + alignment);
            new_block.memory.reset(
                static_cast<char*>(aligned_alloc(alignof(std::max_align_t),
                                                       new_block.size)));
            if (!new_block.memory) {
                failed_allocs_.fetch_add(1, std::memory_order_relaxed);
                return Buffer{};
            }
            new_block.used = 0;
            arena_blocks_.push_back(std::move(new_block));
            active_arena_idx_ = arena_blocks_.size() - 1;

            ptr = arena_bump_alloc(arena_blocks_[active_arena_idx_], bytes, alignment);
            if (!ptr) {
                failed_allocs_.fetch_add(1, std::memory_order_relaxed);
                return Buffer{};  // 极端情况：bytes > block_size 且对齐失败
            }
        }

        tier2_allocs_.fetch_add(1, std::memory_order_relaxed);
        total_allocated_.fetch_add(bytes, std::memory_order_relaxed);
        auto new_total = total_allocated_.load(std::memory_order_relaxed);
        auto peak = peak_allocated_.load(std::memory_order_relaxed);
        while (new_total > peak &&
               !peak_allocated_.compare_exchange_weak(peak, new_total,
                       std::memory_order_relaxed));

        // Arena 分配不支持 release()（整体在 reset_arenas() 时回收）
        return Buffer(ptr, bytes,
            [this](void*, std::size_t) noexcept {
                // Arena 不支持单个释放；仅在统计中记录
                // 实际内存在 reset_arenas() 时统一回收
            });
    }

    // --- 第 3 层：直通系统分配（超大对象） ---
    {
        std::lock_guard<std::mutex> lock(arena_mutex_);

        void* ptr = aligned_alloc(alignment, bytes);
        if (!ptr) {
            failed_allocs_.fetch_add(1, std::memory_order_relaxed);
            return Buffer{};
        }
        // 清零（防御性）
        std::memset(ptr, 0, bytes);

        tier3_allocs_.fetch_add(1, std::memory_order_relaxed);
        total_allocated_.fetch_add(bytes, std::memory_order_relaxed);
        auto new_total = total_allocated_.load(std::memory_order_relaxed);
        auto peak = peak_allocated_.load(std::memory_order_relaxed);
        while (new_total > peak &&
               !peak_allocated_.compare_exchange_weak(peak, new_total,
                       std::memory_order_relaxed));

        return Buffer(ptr, bytes,
            [this](void* p, std::size_t sz) noexcept {
                aligned_free(p);
                total_allocated_.fetch_sub(sz, std::memory_order_relaxed);
            });
    }
}

// =============================================================================
// release
// =============================================================================

void MemoryPool::release(Buffer&& buffer) noexcept {
    buffer.reset();  // 触发 deleter（归还到第 1 层 freelist 或 free）
}

// =============================================================================
// Arena 管理
// =============================================================================

void MemoryPool::reset_arenas() noexcept {
    std::lock_guard<std::mutex> lock(arena_mutex_);
    // 保留第一个块以减少后续分配开销
    if (arena_blocks_.size() > 1) {
        arena_blocks_.erase(arena_blocks_.begin() + 1, arena_blocks_.end());
    }
    if (!arena_blocks_.empty()) {
        arena_blocks_[0].used = 0;
    }
    active_arena_idx_ = 0;
    total_allocated_.store(0, std::memory_order_relaxed);
}

// =============================================================================
// 统计
// =============================================================================

AllocationStats MemoryPool::stats() const noexcept {
    AllocationStats s;
    s.bytes_allocated   = total_allocated_.load(std::memory_order_relaxed);
    s.peak_bytes        = peak_allocated_.load(std::memory_order_relaxed);
    s.total_allocations = tier1_allocs_.load(std::memory_order_relaxed)
                        + tier2_allocs_.load(std::memory_order_relaxed)
                        + tier3_allocs_.load(std::memory_order_relaxed);
    s.failed_allocations = failed_allocs_.load(std::memory_order_relaxed);
    return s;
}

void MemoryPool::set_budget(MemoryBudget budget) noexcept {
    std::lock_guard<std::mutex> lock(arena_mutex_);
    budget_ = std::move(budget);
}

std::array<std::uint64_t, 6> MemoryPool::bucket_hits() const noexcept {
    std::array<std::uint64_t, 6> result{};
    for (int i = 0; i < 6; ++i) {
        result[i] = buckets_[i].hits.load(std::memory_order_relaxed);
    }
    return result;
}

std::array<std::uint64_t, 6> MemoryPool::bucket_misses() const noexcept {
    std::array<std::uint64_t, 6> result{};
    for (int i = 0; i < 6; ++i) {
        result[i] = buckets_[i].misses.load(std::memory_order_relaxed);
    }
    return result;
}

}  // namespace memory
}  // namespace openocean
