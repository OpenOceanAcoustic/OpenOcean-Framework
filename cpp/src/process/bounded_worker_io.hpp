#pragma once
#include <atomic>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <string>

#include "openocean/process/process_lifecycle.hpp"
namespace openocean::process::detail {
#ifdef _WIN32
class UniqueHandle {
public:
    UniqueHandle() = default;
    explicit UniqueHandle(HANDLE handle) noexcept : handle_(handle) {}
    ~UniqueHandle() { reset(); }

    UniqueHandle(const UniqueHandle&) = delete;
    UniqueHandle& operator=(const UniqueHandle&) = delete;
    UniqueHandle(UniqueHandle&& other) noexcept : handle_(other.release()) {}
    UniqueHandle& operator=(UniqueHandle&& other) noexcept {
        if (this != &other) reset(other.release());
        return *this;
    }

    [[nodiscard]] HANDLE get() const noexcept { return handle_; }
    [[nodiscard]] bool valid() const noexcept {
        return handle_ != nullptr && handle_ != INVALID_HANDLE_VALUE;
    }
    [[nodiscard]] HANDLE release() noexcept {
        HANDLE out = handle_;
        handle_ = nullptr;
        return out;
    }
    void reset(HANDLE next = nullptr) noexcept {
        if (valid()) CloseHandle(handle_);
        handle_ = next;
    }

private:
    HANDLE handle_ = nullptr;
};
void read_windows_stream(HANDLE handle, std::size_t max_bytes, bool split_lines,
                         std::deque<std::string>& lines, std::string& text, bool& truncated,
                         bool& closed, std::mutex& mutex, std::condition_variable& cv,
                         const std::atomic<bool>& stop);
#else
void read_posix_stream(int fd, std::size_t max_bytes, bool split_lines,
                       std::deque<std::string>& lines, std::string& text, bool& truncated,
                       bool& closed, std::mutex& mutex, std::condition_variable& cv,
                       const std::atomic<bool>& stop);
#endif
}  // namespace openocean::process::detail
