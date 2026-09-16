#pragma once
/// @file cache_store.hpp
/// @brief CacheStore — 缓存存储抽象接口与文件实现。
///
/// 设计原则（来自基础设施设计评审 §11）：
///   - 支持 Put/Get/Delete/Exists 操作。
///   - 文件级存储，并发读安全。
///   - 缓存损坏时自动检测并丢弃（通过校验和）。

#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "cache_key.hpp"
#include "cache_policy.hpp"
#include "openocean/base/result.hpp"
#include "openocean/base/status.hpp"

namespace openocean {
namespace cache {

/// @brief 缓存条目（原始字节）。
struct CacheEntry {
    std::vector<std::uint8_t> data;    ///< 缓存数据
    std::string content_type;          ///< MIME 类型或自定义标签
    std::string producer;              ///< 生成该缓存条目的节点/插件/运行器标识
    std::uint32_t schema_version = 1;  ///< 缓存文件载荷语义版本
    std::int64_t created_unix_millis = 0;  ///< Unix epoch 毫秒；0 表示 put() 时填充
};

/// @brief 缓存存储抽象接口。
///
/// 实现：
///   - FileCacheStore：基于文件系统。
///   - (未来) MemoryCacheStore：基于内存。
///   - (未来) S3CacheStore：基于对象存储。
class CacheStore {
public:
    virtual ~CacheStore() = default;

    /// @brief 存入缓存条目。
    virtual Status put(const CacheKey& key, const CacheEntry& entry) = 0;

    /// @brief 获取缓存条目。未命中返回 ErrorCode::kFileNotFound。
    virtual Result<CacheEntry> get(const CacheKey& key) = 0;

    /// @brief 删除缓存条目。
    virtual Status remove(const CacheKey& key) = 0;

    /// @brief 检查缓存条目是否存在。
    virtual bool exists(const CacheKey& key) const = 0;

    /// @brief 获取缓存策略（只读）。
    [[nodiscard]] virtual const CachePolicy& policy() const = 0;
};

/// @brief 基于文件系统的缓存存储实现。
///
/// 文件结构（P0 修复后）：
/// @code
///   <cache_root>/
///     <node_name>/
///       <hex_fingerprint[0:2]>/
///         <hex_fingerprint>.cache   （内含 magic "OOC0" + XXH64 checksum + 数据）
/// @endcode
///
/// 校验和保护：每个 .cache 文件头包含 4 字节 magic + 8 字节 XXH64 checksum，
/// 读取时自动校验。损坏或截断的文件返回 kCacheCorrupt。
class FileCacheStore : public CacheStore {
public:
    /// @brief 构造。
    /// @param root_dir 缓存根目录。
    /// @param policy 缓存策略。
    explicit FileCacheStore(std::string root_dir, CachePolicy policy = CachePolicy{});

    Status put(const CacheKey& key, const CacheEntry& entry) override;
    Result<CacheEntry> get(const CacheKey& key) override;
    Status remove(const CacheKey& key) override;
    bool exists(const CacheKey& key) const override;
    [[nodiscard]] const CachePolicy& policy() const override { return policy_; }

private:
    /// @brief 将 CacheKey 映射为文件路径。
    [[nodiscard]] std::string key_to_path(const CacheKey& key) const;

    struct Index;
    std::shared_ptr<Index> index_;
    Status reserve_capacity(const std::string& path, std::uintmax_t bytes);
    void remember_locked(const std::string& path, std::uintmax_t bytes);
    std::string root_dir_;
    CachePolicy policy_;
    // Publication serializes capacity changes, never reader index access.
    mutable std::mutex publication_mutex_;
    mutable std::mutex mutex_;
};

}  // namespace cache
}  // namespace openocean
