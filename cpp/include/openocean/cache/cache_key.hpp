#pragma once
/// @file cache_key.hpp
/// @brief CacheKey — 缓存查找键。

#include "openocean/hashing/digest.hpp"

#include <string>

namespace openocean {
namespace cache {

/// @brief 缓存键：由 Fingerprint 生成，用于 CacheStore 的 Put/Get。
struct CacheKey {
    hashing::Digest fingerprint;   ///< 内容指纹
    std::string node_name;          ///< 节点名称（用于人工审计）
    std::string plugin_version;     ///< 插件版本（用于审计）

    /// @brief 转换为可读字符串（如 "example.compute@v1.2.3:abc123...def456"）。
    [[nodiscard]] std::string to_string() const;
};

}  // namespace cache
}  // namespace openocean
