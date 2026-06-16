/// @file atomic_file_writer.cpp
/// @brief AtomicFileWriter 实现 — 跨平台原子文件写入。
///
/// P1 修复：
///   - <io.h> 移入 _WIN32 条件编译（POSIX 平台不 include）。
///   - POSIX 分支使用 "wb" 替代非标准 "wbe"（fsync 在 commit 阶段完成）。
///   - open() 移除 noexcept（make_temp_path 可能抛 bad_alloc，避免 terminate）。

#include "openocean/resource/atomic_file_writer.hpp"

#include <cstdio>
#include <cstring>
#include <random>

#ifdef _WIN32
#include <io.h>      // _fileno, _commit
#include <windows.h>
#else
#include <unistd.h>  // fsync, fileno, unlink
#endif

namespace openocean {
namespace resource {

namespace {
    std::string make_temp_path(const std::string& target) {
        std::random_device rd;
        std::mt19937 gen(rd());
        std::uniform_int_distribution<> dist(0, 15);
        const char hex[] = "0123456789abcdef";
        char suffix[9] = {};
        for (int i = 0; i < 8; ++i) suffix[i] = hex[dist(gen)];
        return target + ".tmp." + std::string(suffix, 8);
    }

    bool atomic_rename(const std::string& from, const std::string& to) {
#ifdef _WIN32
        return MoveFileExA(from.c_str(), to.c_str(),
                           MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
#else
        return rename(from.c_str(), to.c_str()) == 0;
#endif
    }

    void remove_file(const std::string& path) noexcept {
#ifdef _WIN32
        DeleteFileA(path.c_str());
#else
        unlink(path.c_str());
#endif
    }
}  // namespace

// =============================================================================
// 构造 / 析构
// =============================================================================

AtomicFileWriter::~AtomicFileWriter() noexcept {
    rollback();
}

AtomicFileWriter::AtomicFileWriter(AtomicFileWriter&& other) noexcept
    : target_path_(std::move(other.target_path_))
    , temp_path_(std::move(other.temp_path_))
    , file_(other.file_)
    , committed_(other.committed_)
{
    other.file_ = nullptr;
    other.committed_ = false;
}

AtomicFileWriter& AtomicFileWriter::operator=(AtomicFileWriter&& other) noexcept {
    if (this != &other) {
        rollback();
        target_path_ = std::move(other.target_path_);
        temp_path_   = std::move(other.temp_path_);
        file_        = other.file_;
        committed_   = other.committed_;
        other.file_      = nullptr;
        other.committed_ = false;
    }
    return *this;
}

// =============================================================================
// 操作
// =============================================================================

Status AtomicFileWriter::open() {  // 移除 noexcept: make_temp_path 可能抛 bad_alloc
    if (file_) return Status::Error(ErrorCode::kInternal, "AtomicFileWriter: already open");

    temp_path_ = make_temp_path(target_path_);

#ifdef _WIN32
    if (fopen_s(&file_, temp_path_.c_str(), "wb") != 0) {
        file_ = nullptr;
    }
#else
    file_ = std::fopen(temp_path_.c_str(), "wb");  // "wbe" 是非标准扩展 → "wb"
#endif

    if (!file_) {
        return Status::Error(ErrorCode::kIoError, "无法创建临时文件: " + temp_path_);
    }
    return Status::Ok();
}

Status AtomicFileWriter::write(const void* data, std::size_t size_bytes) noexcept {
    if (!file_) {
        return Status::Error(ErrorCode::kInternal, "AtomicFileWriter: not open");
    }
    if (data == nullptr || size_bytes == 0) {
        return Status::Ok();
    }

    std::size_t written = std::fwrite(data, 1, size_bytes, file_);
    if (written != size_bytes) {
        return Status::Error(ErrorCode::kIoError,
            "写入不完整: " + std::to_string(written) + "/" + std::to_string(size_bytes));
    }
    return Status::Ok();
}

Status AtomicFileWriter::commit() noexcept {
    if (!file_) {
        return Status::Error(ErrorCode::kInternal, "AtomicFileWriter: not open");
    }

    // 1. 刷新用户态缓冲
    if (std::fflush(file_) != 0) {
        return Status::Error(ErrorCode::kIoError, "fflush 失败");
    }

    // 2. 数据持久化（fsync / FlushFileBuffers）
#ifdef _WIN32
    int fd = _fileno(file_);
    if (_commit(fd) != 0) {
        return Status::Error(ErrorCode::kIoError, "_commit 失败");
    }
#else
    int fd = fileno(file_);
    if (fsync(fd) != 0) {
        return Status::Error(ErrorCode::kIoError, "fsync 失败");
    }
#endif

    // 3. 关闭文件
    std::fclose(file_);
    file_ = nullptr;

    // 4. 原子 rename
    if (!atomic_rename(temp_path_, target_path_)) {
        committed_ = false;
        remove_file(temp_path_);
        return Status::Error(ErrorCode::kIoError, "rename 失败: " + temp_path_);
    }

    committed_ = true;
    return Status::Ok();
}

void AtomicFileWriter::rollback() noexcept {
    if (file_) {
        std::fclose(file_);
        file_ = nullptr;
    }
    if (!committed_ && !temp_path_.empty()) {
        remove_file(temp_path_);
    }
}

}  // namespace resource
}  // namespace openocean
