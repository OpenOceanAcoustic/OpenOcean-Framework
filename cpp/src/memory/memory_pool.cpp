/// @file memory_pool.cpp
/// @brief MemoryPool 实现 — mimalloc 后端 + 预算控制 + 统计。
///
/// mimalloc 内部自动处理：
///   - 小对象缓存（thread-local heap，无锁分配）
///   - 页面级分配和释放
///   - 大对象 mmap/VirtualAlloc
///   - aligned allocation（mi_malloc_aligned / mi_zalloc_aligned）
///   - 安全释放（mi_free 自动检测分配大小和对齐）
///
/// 本层职责：
///   - MemoryBudget 强制（分配前检查，超限拒绝）
///   - 原子统计（alloc/free/peak/failed）
///   - Buffer RAII 包装 + 自动归还

#include "openocean/memory/memory_pool.hpp"

// -----------------------------------------------------------------------------
// 后端选择：mimalloc（优先）→ std::malloc（降级）
// -----------------------------------------------------------------------------
#if defined(OPENOCEAN_USE_MIMALLOC) || __has_include(<mimalloc.h>)
    #include <mimalloc.h>
    #define OO_MI_AVAILABLE 1
#else
    #include <cstdlib>
    #ifdef _WIN32
        #include <malloc.h>  // _aligned_malloc / _aligned_free
    #endif
    #define OO_MI_AVAILABLE 0
    // 降级：使用标准 C 分配器（跨平台兼容层）
    namespace {
        inline void* mi_malloc(std::size_t size) { return std::malloc(size); }
        inline void* mi_malloc_aligned(std::size_t size, std::size_t align) {
            // 对齐分配：Windows 用 _aligned_malloc，POSIX 用 aligned_alloc
            std::size_t adjusted = ((size + align - 1) / align) * align;
        #ifdef _WIN32
            return _aligned_malloc(adjusted, align);
        #else
            return ::aligned_alloc(align, adjusted);
        #endif
        }
        inline void mi_free(void* p) noexcept {
        #ifdef _WIN32
            _aligned_free(p);
        #else
            std::free(p);
        #endif
        }
    }
#endif

#include <cstring>

namespace openocean {
namespace memory {

// =============================================================================
// 构造 / 析构
// =============================================================================

MemoryPool::MemoryPool(MemoryBudget budget) noexcept
    : budget_(std::move(budget))
{
    // mimalloc 在首次 mi_malloc 时自动初始化线程本地堆，无需手动初始化
}

MemoryPool::~MemoryPool() noexcept {
    // mimalloc 在线程退出时自动清理 thread-local heap
    // 全局状态在进程退出时由 mimalloc 自动处理
}

// =============================================================================
// allocate — 主分配入口
// =============================================================================

Buffer MemoryPool::allocate(std::size_t bytes, std::size_t alignment) noexcept {
    // --- 防御性检查 ---
    if (bytes == 0) return Buffer{};

    // 对齐必须是 2 的幂
    if ((alignment & (alignment - 1)) != 0) {
        return Buffer{};
    }

    // --- 预算检查 ---
    auto cur = total_allocated_.load(std::memory_order_acquire);
    if (budget_.max_bytes > 0 && cur + bytes > budget_.max_bytes) {
        failed_allocs_.fetch_add(1, std::memory_order_relaxed);
        return Buffer{};
    }

    // --- mimalloc 分配 ---
    void* ptr = nullptr;
    if (alignment > alignof(std::max_align_t)) {
        // 超过默认对齐 → 使用 mi_malloc_aligned
        ptr = mi_malloc_aligned(bytes, alignment);
    } else {
        // 常规对齐 → mi_malloc（更快）
        ptr = mi_malloc(bytes);
    }

    if (!ptr) {
        failed_allocs_.fetch_add(1, std::memory_order_relaxed);
        return Buffer{};
    }

    // 清零（防御性：避免信息泄漏，同时方便调试）
    std::memset(ptr, 0, bytes);

    // --- 更新统计 ---
    total_allocs_.fetch_add(1, std::memory_order_relaxed);
    auto new_total = total_allocated_.fetch_add(bytes, std::memory_order_relaxed) + bytes;

    // CAS 更新峰值
    auto peak = peak_allocated_.load(std::memory_order_relaxed);
    while (new_total > peak &&
           !peak_allocated_.compare_exchange_weak(peak, new_total,
                   std::memory_order_relaxed));

    // --- 返回 Buffer，deleter 调用 mi_free + 更新统计 ---
    return Buffer(ptr, bytes, [this](void* p, std::size_t sz) noexcept {
        // mi_free 从指针内部元数据自动推断大小，无需显式传 size
        mi_free(p);
        total_allocated_.fetch_sub(sz, std::memory_order_relaxed);
        total_frees_.fetch_add(1, std::memory_order_relaxed);
    });
}

// =============================================================================
// release
// =============================================================================

void MemoryPool::release(Buffer&& buffer) noexcept {
    buffer.reset();  // 触发 deleter → mi_free + 统计更新
}

// =============================================================================
// 统计
// =============================================================================

AllocationStats MemoryPool::stats() const noexcept {
    AllocationStats s;
    s.bytes_allocated    = total_allocated_.load(std::memory_order_relaxed);
    s.peak_bytes         = peak_allocated_.load(std::memory_order_relaxed);
    s.total_allocations  = total_allocs_.load(std::memory_order_relaxed);
    s.total_deallocations = total_frees_.load(std::memory_order_relaxed);
    s.failed_allocations = failed_allocs_.load(std::memory_order_relaxed);
    return s;
}

void MemoryPool::set_budget(MemoryBudget budget) noexcept {
    budget_ = std::move(budget);
}

void MemoryPool::reset_stats() noexcept {
    total_allocated_.store(0, std::memory_order_relaxed);
    peak_allocated_.store(0, std::memory_order_relaxed);
    total_allocs_.store(0, std::memory_order_relaxed);
    total_frees_.store(0, std::memory_order_relaxed);
    failed_allocs_.store(0, std::memory_order_relaxed);
}

}  // namespace memory
}  // namespace openocean
