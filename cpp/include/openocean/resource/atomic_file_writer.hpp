#pragma once
/// @file atomic_file_writer.hpp
/// @brief AtomicFileWriter — 原子化文件写入（写临时文件 → rename）。
///
/// 保证：要么写入完整文件，要么不修改目标文件（绝不出现半写文件）。
///
/// 用于：
///   - CacheStore 写入缓存文件
///   - RunSnapshot 写入 JSON
///   - 配置文件保存

#include "openocean/base/status.hpp"

#include <cstdint>
#include <filesystem>
#include <string>

namespace openocean {
namespace resource {

/// @brief 原子化文件写入器。
///
/// 写入流程：
///   1. open()  → 创建临时文件（<target>.tmp.<random>）
///   2. write() → 写入数据（可多次调用）
///   3. commit()→ fsync + rename 到目标路径
///   4. 析构或 rollback() → 删除临时文件
///
/// 使用示例：
/// @code
///   AtomicFileWriter writer("output.json");
///   writer.open();
///   writer.write(json_data.data(), json_data.size());
///   writer.commit();  // 原子替换
/// @endcode
class AtomicFileWriter {
public:
    /// @brief 构造（不立即创建文件）。
    explicit AtomicFileWriter(std::filesystem::path target_path) noexcept
        : target_path_(std::move(target_path)) {}

    /// @brief 析构：如果未 commit() 则 rollback()。
    ~AtomicFileWriter() noexcept;

    // 禁止拷贝，允许移动
    AtomicFileWriter(const AtomicFileWriter&) = delete;
    /// On cleanup failure the moved-from object retains the previous resource for retry.
    AtomicFileWriter& operator=(const AtomicFileWriter&) = delete;
    AtomicFileWriter(AtomicFileWriter&&) noexcept;
    /// On cleanup failure the moved-from object retains the previous resource for retry.
    AtomicFileWriter& operator=(AtomicFileWriter&&) noexcept;

    // -------------------------------------------------------------------------
    // 操作
    // -------------------------------------------------------------------------

    /// @brief 创建临时文件并打开写入。
    /// @return Status::Ok() 成功，否则失败。
    /// 注意：非 noexcept，因内部可能分配临时路径字符串（std::bad_alloc）。
    [[nodiscard]] Status open();

    /// @brief 写入数据到临时文件。
    /// @return Status::Ok() 成功。
    [[nodiscard]] Status write(const void* data, std::size_t size_bytes);

    /// @brief 提交：fsync + 原子 rename 到目标路径。
    /// @return Status::Ok() 成功。
    /// committed() remains true if publication succeeded but directory durability failed.
    [[nodiscard]] Status commit();

    /// @brief 回滚：删除临时文件。
    void rollback() noexcept;
    /// Explicit rollback reports close/unlink errors; failed deletion can be retried.
    [[nodiscard]] Status rollback_checked();
    /// Failed fallback rollback attempts (including destruction).
    [[nodiscard]] static std::uint64_t cleanup_failure_count() noexcept;

    /// @brief 是否已打开。
    [[nodiscard]] bool is_open() const noexcept { return file_ != nullptr; }

    /// @brief 是否已提交。
    [[nodiscard]] bool committed() const noexcept { return committed_; }

    /// @brief 目标路径。
    [[nodiscard]] const std::filesystem::path& target_path() const noexcept { return target_path_; }

private:
    std::filesystem::path target_path_;
    std::filesystem::path temp_path_;
    std::FILE* file_ = nullptr;
    bool committed_ = false;
};

}  // namespace resource
}  // namespace openocean
