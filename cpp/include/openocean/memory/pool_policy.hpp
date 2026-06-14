#pragma once
/// @file pool_policy.hpp
/// @brief ObjectPool 的配置策略结构体。
///
/// 控制对象池的容量、增长策略和 Debug 模式检查行为。

#include <cstddef>

namespace openocean {
namespace memory {

// =============================================================================
// PoolPolicy — 对象池行为配置
// =============================================================================

/// @brief 对象池的策略参数。
///
/// 所有字段均可单独配置。max_capacity 为 0 表示无上限（不推荐用于长时间运行的服务）。
struct PoolPolicy {
    /// @brief 对象池最大容量（0 = 无上限）。
    /// 超过容量时的行为由 on_overflow 决定（见下文）。
    std::size_t max_capacity = 1024;

    /// @brief 初始预分配数量。
    /// 如果为 0，则按需分配（lazy allocation）。
    std::size_t prealloc_count = 0;

    /// @brief 当池满时是否允许动态增长超过 max_capacity。
    /// true  → 池可以临时超出上限（但有警告日志）。
    /// false → 严格拒绝 acquire()，返回空 PooledPtr。
    bool allow_overflow = false;

    /// @brief 调用 trim() 时保留的最小空闲对象数。
    std::size_t min_idle = 4;

    /// @brief Debug 模式下是否启用 use-after-return 检测。
    /// 开启后会有轻微性能开销（每次 acquire/release 多一次标记检查）。
    bool debug_checks = true;
};

}  // namespace memory
}  // namespace openocean
