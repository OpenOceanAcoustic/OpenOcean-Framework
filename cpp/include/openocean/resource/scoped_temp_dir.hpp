#pragma once
/// @file scoped_temp_dir.hpp
/// @brief ScopedTempDir — RAII 临时目录。
///
/// 构造时在系统临时目录下创建目录，析构时自动递归删除。
/// 支持手动释放（release()）以保留目录供审计。

#include <cstdint>
#include <filesystem>
#include <string>

#include "openocean/base/status.hpp"

namespace openocean {
namespace resource {

// =============================================================================
// ScopedTempDir — RAII 临时目录
// =============================================================================

/// @brief 持有临时目录的所有权。
///
/// 使用方式：
///   1. 创建后通过 path() 获取实际路径。
///   2. 析构时自动递归删除目录及其中所有内容。
///   3. 调用 release() 放弃所有权，保留目录（如节点失败时用于审计）。
///
/// @note Native filesystem paths are used on both platforms; cleanup does not follow symlinks.
class ScopedTempDir {
public:
    /// @brief 在系统临时目录下创建子目录。
    /// @param prefix 目录名前缀（默认为 "openocean_"）。
    /// @throws std::runtime_error 如果创建失败。
    explicit ScopedTempDir(const std::string& prefix = "openocean_",
                           const std::filesystem::path& root = {});

    /// @brief 析构时递归删除目录。
    ~ScopedTempDir();

    // 禁止拷贝，允许移动
    ScopedTempDir(const ScopedTempDir&) = delete;
    /// On cleanup failure the moved-from object retains the previous directory for retry.
    ScopedTempDir& operator=(const ScopedTempDir&) = delete;
    ScopedTempDir(ScopedTempDir&& other) noexcept;
    /// On cleanup failure the moved-from object retains the previous directory for retry.
    ScopedTempDir& operator=(ScopedTempDir&& other) noexcept;

    /// @brief 临时目录的完整路径。
    [[nodiscard]] const std::string& path() const noexcept { return path_; }

    /// @brief 放弃所有权：析构时不再删除目录。
    /// 调用后 path() 仍返回路径，但目录不再被托管。
    [[nodiscard]] std::string release();

    /// Explicit cleanup reports errors and retains ownership so callers may retry.
    [[nodiscard]] Status cleanup();
    /// Failed fallback cleanups observed by noexcept destructors.
    [[nodiscard]] static std::uint64_t cleanup_failure_count() noexcept;

    /// @brief 是否持有有效的临时目录。
    [[nodiscard]] bool valid() const noexcept { return !path_.empty(); }

private:
    std::string path_;
    bool owns_ = false;  ///< 是否在析构时删除
};

}  // namespace resource
}  // namespace openocean
