#pragma once
/// @file file_handle.hpp
/// @brief FileHandle — 文件句柄的 RAII 包装（轻量，Phase 1 MVP）。

#include <cstdio>
#include <string>

namespace openocean {
namespace resource {

/// @brief 文件句柄的 RAII 包装。
/// 析构时自动 fclose，支持移动语义。
class FileHandle {
public:
    FileHandle() = default;

    explicit FileHandle(std::FILE* file, const std::string& path = {})
        : file_(file), path_(path) {}

    ~FileHandle() { close(); }

    FileHandle(FileHandle&& other) noexcept
        : file_(other.file_), path_(std::move(other.path_))
    {
        other.file_ = nullptr;
    }

    FileHandle& operator=(FileHandle&& other) noexcept {
        if (this != &other) {
            close();
            file_ = other.file_;
            path_ = std::move(other.path_);
            other.file_ = nullptr;
        }
        return *this;
    }

    FileHandle(const FileHandle&) = delete;
    FileHandle& operator=(const FileHandle&) = delete;

    [[nodiscard]] std::FILE* get() const noexcept { return file_; }
    [[nodiscard]] const std::string& path() const noexcept { return path_; }
    [[nodiscard]] bool valid() const noexcept { return file_ != nullptr; }

    void close() noexcept {
        if (file_) {
            std::fclose(file_);
            file_ = nullptr;
        }
    }

private:
    std::FILE* file_ = nullptr;
    std::string path_;
};

}  // namespace resource
}  // namespace openocean
