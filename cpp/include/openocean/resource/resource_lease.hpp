#pragma once
/// @file resource_lease.hpp
/// @brief ResourceLease — 带超时的资源租约（骨架，为后续分布式场景预留）。

#include <chrono>
#include <string>

namespace openocean {
namespace resource {

/// @brief 资源租约（骨架）。
///
/// 为未来分布式执行场景预留：节点执行前获取租约，超时自动释放。
/// Phase 1 MVP 不实现实际功能。
struct ResourceLease {
    std::string resource_id;
    std::chrono::steady_clock::time_point expires_at;
    bool valid = false;

    [[nodiscard]] bool is_expired() const noexcept {
        return !valid || std::chrono::steady_clock::now() > expires_at;
    }
};

}  // namespace resource
}  // namespace openocean
