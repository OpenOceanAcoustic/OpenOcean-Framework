#pragma once

// Shared platform mechanics for one-shot and persistent process adapters.
// This is fault containment, not a sandbox for deliberately escaping children.
#include <array>
#include <atomic>
#include <chrono>
#include <string_view>
#include <thread>
#include <vector>

#include "openocean/concurrency/cancellation_token.hpp"

#ifdef _WIN32
#include <windows.h>
#else
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cerrno>
#endif

namespace openocean::process::detail {

inline constexpr std::chrono::milliseconds kCleanupTimeout{2000};

#ifdef _WIN32
// An allow-list prevents simultaneously launching workers from inheriting one
// another's pipe ends and keeping unrelated runs alive.
class InheritedHandles {
public:
    explicit InheritedHandles(std::array<HANDLE, 3> handles) : handles_(handles) {
        SIZE_T bytes = 0;
        (void)InitializeProcThreadAttributeList(nullptr, 1, 0, &bytes);
        if (bytes == 0) return;
        storage_.resize(bytes);
        auto* attributes = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(storage_.data());
        if (!InitializeProcThreadAttributeList(attributes, 1, 0, &bytes)) return;
        attributes_ = attributes;
        valid_ =
            UpdateProcThreadAttribute(attributes_, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
                                      handles_.data(), sizeof(handles_), nullptr, nullptr) != FALSE;
    }
    ~InheritedHandles() {
        if (attributes_) DeleteProcThreadAttributeList(attributes_);
    }
    InheritedHandles(const InheritedHandles&) = delete;
    InheritedHandles& operator=(const InheritedHandles&) = delete;
    [[nodiscard]] bool valid() const noexcept { return valid_; }
    [[nodiscard]] LPPROC_THREAD_ATTRIBUTE_LIST get() const noexcept { return attributes_; }

private:
    std::array<HANDLE, 3> handles_;
    std::vector<unsigned char> storage_;
    LPPROC_THREAD_ATTRIBUTE_LIST attributes_ = nullptr;
    bool valid_ = false;
};

class ProcessJob {
public:
    ProcessJob() = default;
    ProcessJob(const ProcessJob&) = delete;
    ProcessJob& operator=(const ProcessJob&) = delete;
    ~ProcessJob() {
        if (job_ != nullptr) CloseHandle(job_);
    }

    // The caller MUST create the child suspended. No plugin instruction executes
    // unless ownership of the complete process tree is established successfully.
    [[nodiscard]] bool bind_and_resume(HANDLE process, HANDLE thread) noexcept {
        job_ = CreateJobObjectW(nullptr, nullptr);
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
        limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        if (job_ == nullptr ||
            !SetInformationJobObject(job_, JobObjectExtendedLimitInformation, &limits,
                                     sizeof(limits)) ||
            !AssignProcessToJobObject(job_, process) ||
            ResumeThread(thread) == static_cast<DWORD>(-1)) {
            (void)TerminateProcess(process, 1U);
            (void)WaitForSingleObject(process, static_cast<DWORD>(kCleanupTimeout.count()));
            return false;
        }
        return true;
    }

    [[nodiscard]] bool terminate(HANDLE process) noexcept {
        const bool terminated = job_ != nullptr && TerminateJobObject(job_, 1U);
        return WaitForSingleObject(process, static_cast<DWORD>(kCleanupTimeout.count())) ==
                   WAIT_OBJECT_0 &&
               terminated;
    }

private:
    HANDLE job_ = nullptr;
};

inline bool wait_readable(HANDLE pipe, const std::atomic<bool>& stop) noexcept {
    while (true) {
        DWORD available = 0;
        if (!PeekNamedPipe(pipe, nullptr, 0, nullptr, &available, nullptr)) return false;
        if (available > 0U) return true;
        if (stop.load()) return false;
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
}
#else
// CLOEXEC keeps simultaneous workers from inheriting each other's host pipe ends.
inline int create_pipe(int (&fds)[2]) noexcept {
#ifdef __linux__
    return ::pipe2(fds, O_CLOEXEC);
#else
    if (::pipe(fds) != 0) return -1;
    if (::fcntl(fds[0], F_SETFD, FD_CLOEXEC) == 0 && ::fcntl(fds[1], F_SETFD, FD_CLOEXEC) == 0)
        return 0;
    ::close(fds[0]);
    ::close(fds[1]);
    fds[0] = fds[1] = -1;
    return -1;
#endif
}

inline bool isolate_child() noexcept { return ::setpgid(0, 0) == 0; }
inline bool bind_child(pid_t pid) noexcept {
    // Child also calls setpgid before exec. EACCES means it won the exec race;
    // ESRCH means it already exited, in which case waitpid still reaps it.
    return ::setpgid(pid, pid) == 0 || errno == EACCES || errno == ESRCH;
}
inline bool terminate_tree(pid_t pid) noexcept {
    return pid > 0 && (::kill(-pid, SIGKILL) == 0 || errno == ESRCH);
}
inline bool reap_child(pid_t pid, int& status) noexcept {
    const auto deadline = std::chrono::steady_clock::now() + kCleanupTimeout;
    while (std::chrono::steady_clock::now() < deadline) {
        const auto waited = ::waitpid(pid, &status, WNOHANG);
        if (waited == pid || (waited < 0 && errno == ECHILD)) return true;
        if (waited < 0 && errno != EINTR) return false;
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    return false;
}
inline bool wait_readable(int fd, const std::atomic<bool>& stop) noexcept {
    while (true) {
        pollfd descriptor{fd, POLLIN, 0};
        const auto ready = ::poll(&descriptor, 1, 20);
        if (ready > 0) return (descriptor.revents & (POLLIN | POLLHUP)) != 0;
        if (ready < 0 && errno != EINTR) return false;
        if (stop.load()) return false;
    }
}

// Do not change the host's process-wide SIGPIPE disposition. Block only this
// writing thread and consume only a SIGPIPE generated by this operation.
inline bool write_pipe(int fd, std::string_view text,
                       std::chrono::steady_clock::time_point deadline,
                       const concurrency::CancellationToken& cancellation = {},
                       const concurrency::CancellationToken& owner_shutdown = {}) noexcept {
    sigset_t blocked, previous, pending;
    sigemptyset(&blocked);
    sigaddset(&blocked, SIGPIPE);
    if (::pthread_sigmask(SIG_BLOCK, &blocked, &previous) != 0) return false;
    sigpending(&pending);
    const bool already_pending = sigismember(&pending, SIGPIPE) == 1;
    const int flags = ::fcntl(fd, F_GETFL);
    bool ok = flags >= 0 && ::fcntl(fd, F_SETFL, flags | O_NONBLOCK) == 0;
    std::size_t offset = 0;
    while (ok && offset < text.size()) {
        if (cancellation.is_cancelled() || owner_shutdown.is_cancelled() ||
            std::chrono::steady_clock::now() >= deadline) {
            ok = false;
            break;
        }
        pollfd descriptor{fd, POLLOUT, 0};
        const auto ready = ::poll(&descriptor, 1, 20);
        if (ready < 0 && errno == EINTR) continue;
        if (ready < 0 || (descriptor.revents & (POLLERR | POLLHUP | POLLNVAL)) != 0) {
            ok = false;
            break;
        }
        if (ready == 0) continue;
        const auto written = ::write(fd, text.data() + offset, text.size() - offset);
        if (written < 0 && (errno == EINTR || errno == EAGAIN)) continue;
        if (written <= 0) {
            ok = false;
            break;
        }
        offset += static_cast<std::size_t>(written);
    }
    if (flags >= 0) (void)::fcntl(fd, F_SETFL, flags);
    if (!already_pending) {
        timespec zero{};
        (void)::sigtimedwait(&blocked, nullptr, &zero);
    }
    (void)::pthread_sigmask(SIG_SETMASK, &previous, nullptr);
    return ok;
}
#endif

// Drain already-buffered output on shutdown, but a continuously writing escaped
// pipe owner must not make reader-thread joins unbounded.
template <typename Handle>
inline bool wait_readable_bounded(Handle handle, const std::atomic<bool>& stop,
                                  std::chrono::steady_clock::time_point& drain_deadline) noexcept {
    const auto now = std::chrono::steady_clock::now();
    if (stop.load() && drain_deadline == std::chrono::steady_clock::time_point::max())
        drain_deadline = now + std::chrono::milliseconds(100);
    return now < drain_deadline && wait_readable(handle, stop);
}

}  // namespace openocean::process::detail
