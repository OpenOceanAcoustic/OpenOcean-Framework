#pragma once
/// @file allocation_stats.hpp
/// @brief AllocationStats — 内存池统计信息。

#include <cstddef>

namespace openocean {
namespace memory {

/// @brief 内存池分配统计快照。
struct AllocationStats {
    std::size_t bytes_allocated = 0;      ///< 当前已分配字节数
    std::size_t peak_bytes = 0;           ///< 历史峰值字节数
    std::size_t allocation_count = 0;     ///< 当前活跃分配数
    std::size_t total_allocations = 0;    ///< 累计分配次数
    std::size_t total_deallocations = 0;  ///< 累计释放次数
    std::size_t failed_allocations = 0;   ///< 超出预算的失败次数
};

}  // namespace memory
}  // namespace openocean
