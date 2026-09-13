#pragma once
/// @file memory_budget.hpp
/// @brief MemoryBudget — 内存池的容量上限配置。

#include <cstddef>

namespace openocean {
namespace memory {

/// @brief 内存池的预算配额。
///
/// 超过预算时，MemoryPool::allocate() 返回错误而非静默分配。
/// max_bytes == 0 表示无限制。
struct MemoryBudget {
    std::size_t max_bytes = 0;        ///< 池最大总分配字节数（0 = 无限制）
    std::size_t max_allocations = 0;  ///< 最大同时活跃分配数（0 = 无限制）
};

}  // namespace memory
}  // namespace openocean
