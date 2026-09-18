#pragma once
/// @file cache_policy.hpp
/// @brief CachePolicy — 缓存策略配置。

#include <chrono>
#include <cstddef>

namespace openocean {
namespace cache {

/// @brief 缓存条目保留策略。
struct CachePolicy {
    /// @brief 缓存条目 TTL（0 = 永不过期）。
    std::chrono::seconds ttl{0};

    /// @brief 最大缓存条目数（0 = 无限制）。
    std::size_t max_entries = 0;

    /// @brief 最大缓存总字节数（0 = 无限制）。
    std::size_t max_bytes = 0;

    /// @brief 是否在缓存命中时刷新 TTL。
    bool refresh_on_hit = true;
    // Checked before allocating a cache file buffer, independent of total capacity.
    std::size_t max_entry_bytes = 64U * 1024U * 1024U;
};

}  // namespace cache
}  // namespace openocean
