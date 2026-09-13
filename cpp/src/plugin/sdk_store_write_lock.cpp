#include "sdk_store_write_lock.hpp"

#include <string>
#include <system_error>
#include <utility>

#include "sdk_diagnostics.hpp"

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>

#include <cerrno>
#endif

namespace openocean::plugin::sdk_detail {
namespace {
Status lock_error(ErrorCode code, std::string message) {
    return sdk_status(code, std::move(message), "plugin_store_root",
                      code == ErrorCode::kResourceExhausted
                          ? "Retry after the active plugin store writer completes."
                          : "Check plugin store directory and lock-file permissions.");
}
}  // namespace

PluginStoreWriteGuard::PluginStoreWriteGuard(std::intptr_t native,
                                             std::filesystem::path root) noexcept
    : native_(native), root_(std::move(root)) {}
PluginStoreWriteGuard::~PluginStoreWriteGuard() { release(); }
PluginStoreWriteGuard::PluginStoreWriteGuard(PluginStoreWriteGuard&& other) noexcept
    : native_(std::exchange(other.native_, -1)),
      locked_(std::exchange(other.locked_, false)),
      root_(std::move(other.root_)) {}
PluginStoreWriteGuard& PluginStoreWriteGuard::operator=(PluginStoreWriteGuard&& other) noexcept {
    if (this != &other) {
        release();
        native_ = std::exchange(other.native_, -1);
        locked_ = std::exchange(other.locked_, false);
        root_ = std::move(other.root_);
    }
    return *this;
}

Result<PluginStoreWriteGuard> PluginStoreWriteGuard::acquire(const std::filesystem::path& root) {
    if (root.empty())
        return Result<PluginStoreWriteGuard>::Error(
            lock_error(ErrorCode::kInvalidArgument, "plugin store root is required"));
    std::error_code error;
    auto absolute = std::filesystem::absolute(root, error).lexically_normal();
    if (error)
        return Result<PluginStoreWriteGuard>::Error(lock_error(
            ErrorCode::kInvalidArgument, "cannot resolve plugin store root: " + error.message()));
    // Initial directory and lock-file creation are lock bookkeeping only. No
    // package, registry, generation or staging mutation precedes acquisition.
    std::filesystem::create_directories(absolute, error);
    if (error)
        return Result<PluginStoreWriteGuard>::Error(
            lock_error(ErrorCode::kIoError, "cannot create plugin store root: " + error.message()));
    const auto lock_path = absolute / ".openocean-store-write.lock";
#ifdef _WIN32
    const auto handle = CreateFileW(lock_path.c_str(), GENERIC_READ | GENERIC_WRITE,
                                    FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_ALWAYS,
                                    FILE_ATTRIBUTE_NORMAL, nullptr);
    if (handle == INVALID_HANDLE_VALUE) {
        const auto code = GetLastError();
        return Result<PluginStoreWriteGuard>::Error(lock_error(
            code == ERROR_SHARING_VIOLATION ? ErrorCode::kResourceExhausted : ErrorCode::kIoError,
            "cannot open plugin store writer lock: " + std::to_string(code)));
    }
    PluginStoreWriteGuard guard(reinterpret_cast<std::intptr_t>(handle), std::move(absolute));
    OVERLAPPED overlap{};
    if (!LockFileEx(handle, LOCKFILE_EXCLUSIVE_LOCK | LOCKFILE_FAIL_IMMEDIATELY, 0, 1, 0,
                    &overlap)) {
        const auto code = GetLastError();
        return Result<PluginStoreWriteGuard>::Error(lock_error(
            code == ERROR_LOCK_VIOLATION ? ErrorCode::kResourceExhausted : ErrorCode::kIoError,
            "plugin store writer lock is unavailable: " + std::to_string(code)));
    }
#else
    const int descriptor = ::open(lock_path.c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0600);
    if (descriptor < 0)
        return Result<PluginStoreWriteGuard>::Error(lock_error(
            ErrorCode::kIoError,
            "cannot open plugin store writer lock: " + std::system_category().message(errno)));
    PluginStoreWriteGuard guard(descriptor, std::move(absolute));
    if (::flock(descriptor, LOCK_EX | LOCK_NB) != 0) {
        const auto code = errno;
        return Result<PluginStoreWriteGuard>::Error(lock_error(
            (code == EWOULDBLOCK || code == EAGAIN) ? ErrorCode::kResourceExhausted
                                                    : ErrorCode::kIoError,
            "plugin store writer lock is unavailable: " + std::system_category().message(code)));
    }
#endif
    guard.locked_ = true;
    return Result<PluginStoreWriteGuard>::Ok(std::move(guard));
}

void PluginStoreWriteGuard::release() noexcept {
    if (native_ == -1) return;
#ifdef _WIN32
    const auto handle = reinterpret_cast<HANDLE>(native_);
    OVERLAPPED overlap{};
    if (locked_) (void)UnlockFileEx(handle, 0, 1, 0, &overlap);
    (void)CloseHandle(handle);
#else
    const auto descriptor = static_cast<int>(native_);
    if (locked_) (void)::flock(descriptor, LOCK_UN);
    (void)::close(descriptor);
#endif
    native_ = -1;
    locked_ = false;
    // Never unlink this file: an already-open waiter must lock the same inode.
}

}  // namespace openocean::plugin::sdk_detail
