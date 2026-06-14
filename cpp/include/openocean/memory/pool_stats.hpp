#pragma once
/// @file pool_stats.hpp
/// @brief ObjectPool 的运行时统计信息。

#include <cstddef>

namespace openocean {
namespace memory {

// =============================================================================
// ObjectPoolStats — 对象池统计快照
// =============================================================================

/// @brief 线程安全的只读统计快照。
///
/// 所有计数器为近似值（无锁读取），不应依赖其精确性做决策。
struct ObjectPoolStats {
    std::size_t total_acquires   = 0;  ///< 累计 acquire() 调用次数
    std::size_t total_releases   = 0;  ///< 累计 release() 调用次数
    std::size_t pool_hits        = 0;  ///< 从池中直接获取（无需新建对象）的次数
    std::size_t pool_misses      = 0;  ///< 需要新建对象的次数
    std::size_t current_in_use   = 0;  ///< 当前借出的对象数
    std::size_t current_idle     = 0;  ///< 当前池中空闲对象数
    std::size_t peak_in_use      = 0;  ///< 历史最大借出数
    std::size_t overflow_count   = 0;  ///< 超出 max_capacity 的次数

    /// @brief 命中率：pool_hits / total_acquires（0 如果无获取记录）。
    [[nodiscard]] double hit_rate() const noexcept {
        if (total_acquires == 0) return 0.0;
        return static_cast<double>(pool_hits) / static_cast<double>(total_acquires);
    }
};

}  // namespace memory
}  // namespace openocean
