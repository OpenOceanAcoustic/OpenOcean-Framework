
#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <limits>
#include <map>
#include <memory>
#include <nlohmann/json.hpp>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <utility>

#include "openocean/process/process_lifecycle.hpp"

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
extern char** environ;
#endif
#include "openocean/process/one_shot_process.hpp"
#include "windows_arguments.hpp"
namespace openocean::process {
namespace {
Status process_error(ErrorCode code, std::string message, std::string path, std::string hint) {
    return Status::Error(code, std::move(message), "process.oneshot", {}, {}, std::move(path),
                         std::move(hint));
}
#ifdef _WIN32
class UniqueHandle {
public:
    UniqueHandle() = default;
    explicit UniqueHandle(HANDLE handle) : handle_(handle) {}
    UniqueHandle(const UniqueHandle&) = delete;
    UniqueHandle& operator=(const UniqueHandle&) = delete;
    UniqueHandle(UniqueHandle&& rhs) noexcept : handle_(rhs.release()) {}
    UniqueHandle& operator=(UniqueHandle&& rhs) noexcept {
        if (this != &rhs) reset(rhs.release());
        return *this;
    }
    ~UniqueHandle() { reset(); }

    [[nodiscard]] HANDLE get() const noexcept { return handle_; }
    [[nodiscard]] bool valid() const noexcept {
        return handle_ != nullptr && handle_ != INVALID_HANDLE_VALUE;
    }
    [[nodiscard]] HANDLE release() noexcept {
        HANDLE out = handle_;
        handle_ = nullptr;
        return out;
    }
    void reset(HANDLE handle = nullptr) noexcept {
        if (valid()) CloseHandle(handle_);
        handle_ = handle;
    }

private:
    HANDLE handle_ = nullptr;
};

[[nodiscard]] std::string build_windows_command_line(const OneShotProcessSpec& spec) {
    std::string command_line = detail::quote_windows_arg(spec.executable.string());
    for (const auto& arg : spec.arguments) {
        command_line.push_back(' ');
        command_line += detail::quote_windows_arg(arg);
    }
    return command_line;
}

[[nodiscard]] std::vector<char> build_windows_environment_block(
    const std::unordered_map<std::string, std::string>& overrides) {
    std::map<std::string, std::string, std::less<>> env;
    LPCH raw = GetEnvironmentStringsA();
    if (raw != nullptr) {
        for (LPCH current = raw; *current != '\0'; current += std::strlen(current) + 1U) {
            const std::string entry(current);
            const auto pos = entry.find('=');
            if (pos == std::string::npos || pos == 0U) continue;
            env[entry.substr(0U, pos)] = entry.substr(pos + 1U);
        }
        FreeEnvironmentStringsA(raw);
    }
    for (const auto& [key, value] : overrides) {
        if (!key.empty()) env[key] = value;
    }

    std::vector<char> block;
    for (const auto& [key, value] : env) {
        const auto entry = std::string(key).append("=").append(value);
        block.insert(block.end(), entry.begin(), entry.end());
        block.push_back('\0');
    }
    block.push_back('\0');
    return block;
}

void read_windows_pipe(HANDLE pipe, std::size_t max_bytes, std::string& output, bool& truncated,
                       const std::atomic<bool>& stop) {
    truncated = false;
    std::array<char, 4096> buffer{};
    auto drain_deadline = std::chrono::steady_clock::time_point::max();
    try {
        while (process::detail::wait_readable_bounded(pipe, stop, drain_deadline)) {
            DWORD read = 0;
            const BOOL ok =
                ReadFile(pipe, buffer.data(), static_cast<DWORD>(buffer.size()), &read, nullptr);
            if (!ok || read == 0U) break;
            const auto available = max_bytes > output.size() ? max_bytes - output.size() : 0U;
            const auto take = std::min<std::size_t>(available, read);
            if (take > 0U) output.append(buffer.data(), take);
            if (take < read) truncated = true;
        }
    } catch (...) {
        truncated = true;
    }
}

[[nodiscard]] bool write_windows_pipe(HANDLE pipe, std::string_view data) {
    std::size_t written_total = 0;
    while (written_total < data.size()) {
        const auto remaining = data.size() - written_total;
        const auto chunk = std::min<std::size_t>(remaining, std::numeric_limits<DWORD>::max());
        DWORD written = 0;
        const BOOL ok = WriteFile(pipe, data.data() + written_total, static_cast<DWORD>(chunk),
                                  &written, nullptr);
        if (!ok || written == 0U) return false;
        written_total += written;
    }
    return true;
}
#else
[[nodiscard]] std::vector<std::string> build_posix_environment(
    const std::unordered_map<std::string, std::string>& overrides) {
    std::map<std::string, std::string, std::less<>> env;
    for (char** current = environ; current != nullptr && *current != nullptr; ++current) {
        const std::string entry(*current);
        const auto pos = entry.find('=');
        if (pos == std::string::npos || pos == 0U) continue;
        env[entry.substr(0U, pos)] = entry.substr(pos + 1U);
    }
    for (const auto& [key, value] : overrides) {
        if (!key.empty()) env[key] = value;
    }

    std::vector<std::string> entries;
    entries.reserve(env.size());
    for (const auto& [key, value] : env)
        entries.push_back(std::string(key).append("=").append(value));
    return entries;
}

void read_posix_fd(int fd, std::size_t max_bytes, std::string& output, bool& truncated,
                   const std::atomic<bool>& stop) {
    truncated = false;
    std::array<char, 4096> buffer{};
    auto drain_deadline = std::chrono::steady_clock::time_point::max();
    try {
        while (process::detail::wait_readable_bounded(fd, stop, drain_deadline)) {
            const auto read = ::read(fd, buffer.data(), buffer.size());
            if (read <= 0) break;
            const auto available = max_bytes > output.size() ? max_bytes - output.size() : 0U;
            const auto take = std::min<std::size_t>(available, static_cast<std::size_t>(read));
            if (take > 0U) output.append(buffer.data(), take);
            if (take < static_cast<std::size_t>(read)) truncated = true;
        }
    } catch (...) {
        truncated = true;
    }
    ::close(fd);
}

#endif

}  // namespace
OneShotProcessResult run_one_shot_process(const OneShotProcessSpec& spec,
                                          std::string_view stdin_payload,
                                          const concurrency::CancellationToken& cancellation,
                                          std::shared_ptr<ProcessWorkerBudget> worker_budget,
                                          const void* budget_owner) {
    OneShotProcessResult result;
    const auto execution_deadline = spec.deadline;
    const auto& working_directory = spec.working_directory;
    if (cancellation.is_cancelled() || std::chrono::steady_clock::now() >= spec.deadline) {
        result.status =
            process_error(cancellation.is_cancelled() ? ErrorCode::kCancelled : ErrorCode::kTimeout,
                          "managed process launch interrupted", "deadline",
                          "Start a new request with an available execution budget.");
        return result;
    }
    if (spec.executable.empty()) {
        result.status =
            process_error(ErrorCode::kInvalidArgument, "managed process executable is empty",
                          "executable", "Provide a resolved executable path.");
        return result;
    }
    process::ProcessWorkerPermit worker_permit;
    if (worker_budget) {
        auto permit = worker_budget->acquire(budget_owner, execution_deadline, cancellation);
        if (permit.is_error()) {
            result.status = permit.status();
            return result;
        }
        worker_permit = std::move(permit).value();
    }

#ifdef _WIN32
    SECURITY_ATTRIBUTES security_attributes;
    security_attributes.nLength = sizeof(SECURITY_ATTRIBUTES);
    security_attributes.lpSecurityDescriptor = nullptr;
    security_attributes.bInheritHandle = TRUE;

    HANDLE stdin_read_raw = nullptr;
    HANDLE stdin_write_raw = nullptr;
    HANDLE stdout_read_raw = nullptr;
    HANDLE stdout_write_raw = nullptr;
    HANDLE stderr_read_raw = nullptr;
    HANDLE stderr_write_raw = nullptr;
    if (!CreatePipe(&stdin_read_raw, &stdin_write_raw, &security_attributes, 0) ||
        !CreatePipe(&stdout_read_raw, &stdout_write_raw, &security_attributes, 0) ||
        !CreatePipe(&stderr_read_raw, &stderr_write_raw, &security_attributes, 0)) {
        if (stdin_read_raw != nullptr) CloseHandle(stdin_read_raw);
        if (stdin_write_raw != nullptr) CloseHandle(stdin_write_raw);
        if (stdout_read_raw != nullptr) CloseHandle(stdout_read_raw);
        if (stdout_write_raw != nullptr) CloseHandle(stdout_write_raw);
        if (stderr_read_raw != nullptr) CloseHandle(stderr_read_raw);
        if (stderr_write_raw != nullptr) CloseHandle(stderr_write_raw);
        result.status =
            process_error(ErrorCode::kIoError, "failed to create managed process stdio pipes",
                          "stdio", "Check operating system pipe resources.");
        return result;
    }

    UniqueHandle stdin_read(stdin_read_raw);
    UniqueHandle stdin_write(stdin_write_raw);
    UniqueHandle stdout_read(stdout_read_raw);
    UniqueHandle stdout_write(stdout_write_raw);
    UniqueHandle stderr_read(stderr_read_raw);
    UniqueHandle stderr_write(stderr_write_raw);
    SetHandleInformation(stdin_write.get(), HANDLE_FLAG_INHERIT, 0);
    SetHandleInformation(stdout_read.get(), HANDLE_FLAG_INHERIT, 0);
    SetHandleInformation(stderr_read.get(), HANDLE_FLAG_INHERIT, 0);

    STARTUPINFOEXA startup_info{};
    startup_info.StartupInfo.cb = sizeof(STARTUPINFOEXA);
    startup_info.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    startup_info.StartupInfo.hStdInput = stdin_read.get();
    startup_info.StartupInfo.hStdOutput = stdout_write.get();
    startup_info.StartupInfo.hStdError = stderr_write.get();

    process::detail::InheritedHandles inherited(
        {stdin_read.get(), stdout_write.get(), stderr_write.get()});
    if (!inherited.valid()) {
        result.status = process_error(
            ErrorCode::kIoError, "failed to restrict managed process handle inheritance", "stdio",
            "Check Windows process attribute support and handle permissions.");
        return result;
    }
    startup_info.lpAttributeList = inherited.get();
    PROCESS_INFORMATION process_info{};
    auto command_line = build_windows_command_line(spec);
    std::vector<char> command_buffer(command_line.begin(), command_line.end());
    command_buffer.push_back('\0');
    auto environment_block = build_windows_environment_block(spec.environment);
    std::string executable = spec.executable.string();
    std::string working_directory_text = working_directory.string();

    const BOOL created =
        CreateProcessA(executable.c_str(), command_buffer.data(), nullptr, nullptr, TRUE,
                       CREATE_NO_WINDOW | CREATE_SUSPENDED | EXTENDED_STARTUPINFO_PRESENT,
                       environment_block.empty() ? nullptr : environment_block.data(),
                       working_directory_text.c_str(), &startup_info.StartupInfo, &process_info);
    stdin_read.reset();
    stdout_write.reset();
    stderr_write.reset();
    if (!created) {
        result.status =
            process_error(ErrorCode::kIoError, "failed to launch managed process", "executable",
                          "Check interpreter path, script path, and permissions.");
        return result;
    }

    UniqueHandle process_handle(process_info.hProcess);
    UniqueHandle thread_handle(process_info.hThread);
    process::detail::ProcessJob process_job;
    if (!process_job.bind_and_resume(process_handle.get(), thread_handle.get())) {
        result.status =
            process_error(ErrorCode::kIoError, "failed to isolate managed process tree",
                          "process_tree", "Check Job Object permissions and nesting restrictions.");
        return result;
    }

    std::atomic<bool> stop_readers{false};
    std::thread stdout_thread;
    std::thread stderr_thread;
    std::thread stdin_thread;
    try {
        stdout_thread = std::thread(read_windows_pipe, stdout_read.get(), spec.max_stdout_bytes,
                                    std::ref(result.stdout_text), std::ref(result.stdout_truncated),
                                    std::cref(stop_readers));
        stderr_thread = std::thread(read_windows_pipe, stderr_read.get(), spec.max_stderr_bytes,
                                    std::ref(result.stderr_text), std::ref(result.stderr_truncated),
                                    std::cref(stop_readers));
        stdin_thread = std::thread([&] {
            (void)write_windows_pipe(stdin_write.get(), stdin_payload);
            stdin_write.reset();
        });

    } catch (...) {
        if (!process_job.terminate(process_handle.get())) worker_permit.mark_cleanup_failed();
        stop_readers.store(true);
        if (stdin_thread.joinable()) {
            (void)CancelSynchronousIo(static_cast<HANDLE>(stdin_thread.native_handle()));
            stdin_thread.join();
        }
        if (stdout_thread.joinable()) stdout_thread.join();
        if (stderr_thread.joinable()) stderr_thread.join();
        result.status = process_error(
            ErrorCode::kResourceExhausted, "failed to create managed process I/O threads",
            "stdio.threads", "Release host thread resources before starting another worker.");
        return result;
    }

    const auto deadline = execution_deadline;
    DWORD wait_result = WAIT_TIMEOUT;
    while (!cancellation.is_cancelled() && std::chrono::steady_clock::now() < deadline) {
        wait_result = WaitForSingleObject(process_handle.get(), 10U);
        if (wait_result != WAIT_TIMEOUT) break;
    }
    if (wait_result == WAIT_TIMEOUT) {
        result.timed_out = !cancellation.is_cancelled();
        (void)process_job.terminate(process_handle.get());
    } else if (wait_result != WAIT_OBJECT_0) {
        (void)process_job.terminate(process_handle.get());
        result.status = process_error(
            ErrorCode::kIoError, "failed while waiting for managed process", "process",
            "Retry the worker or inspect the operating system process state.");
    }

    DWORD exit_code = 0;
    if (GetExitCodeProcess(process_handle.get(), &exit_code)) {
        result.exit_code = static_cast<int>(exit_code);
    }
    if (!process_job.terminate(process_handle.get())) {
        worker_permit.mark_cleanup_failed();
        result.status = process_error(
            ErrorCode::kIoError, "managed process tree cleanup failed", "process_tree",
            "Inspect owned process tree and operating system diagnostics.");
    }
    if (stdin_thread.joinable()) {
        (void)CancelSynchronousIo(static_cast<HANDLE>(stdin_thread.native_handle()));
        stdin_thread.join();
    }
    stdin_write.reset();
    stop_readers.store(true);
    if (stdout_thread.joinable()) stdout_thread.join();
    if (stderr_thread.joinable()) stderr_thread.join();
    stdout_read.reset();
    stderr_read.reset();
#else
    std::vector<std::string> owned_args;
    owned_args.reserve(spec.arguments.size() + 2U);
    owned_args.push_back(spec.executable.string());
    owned_args.insert(owned_args.end(), spec.arguments.begin(), spec.arguments.end());
    std::vector<char*> argv;
    argv.reserve(owned_args.size() + 1U);
    for (auto& arg : owned_args) argv.push_back(arg.data());
    argv.push_back(nullptr);

    auto owned_env = build_posix_environment(spec.environment);
    std::vector<char*> envp;
    envp.reserve(owned_env.size() + 1U);
    for (auto& entry : owned_env) envp.push_back(entry.data());
    envp.push_back(nullptr);
    int stdin_pipe[2] = {-1, -1};
    int stdout_pipe[2] = {-1, -1};
    int stderr_pipe[2] = {-1, -1};
    if (process::detail::create_pipe(stdin_pipe) != 0 ||
        process::detail::create_pipe(stdout_pipe) != 0 ||
        process::detail::create_pipe(stderr_pipe) != 0) {
        if (stdin_pipe[0] >= 0) ::close(stdin_pipe[0]);
        if (stdin_pipe[1] >= 0) ::close(stdin_pipe[1]);
        if (stdout_pipe[0] >= 0) ::close(stdout_pipe[0]);
        if (stdout_pipe[1] >= 0) ::close(stdout_pipe[1]);
        if (stderr_pipe[0] >= 0) ::close(stderr_pipe[0]);
        if (stderr_pipe[1] >= 0) ::close(stderr_pipe[1]);
        result.status =
            process_error(ErrorCode::kIoError, "failed to create managed process stdio pipes",
                          "stdio", "Check operating system pipe resources.");
        return result;
    }

    const pid_t pid = ::fork();
    if (pid < 0) {
        ::close(stdin_pipe[0]);
        ::close(stdin_pipe[1]);
        ::close(stdout_pipe[0]);
        ::close(stdout_pipe[1]);
        ::close(stderr_pipe[0]);
        ::close(stderr_pipe[1]);
        result.status =
            process_error(ErrorCode::kIoError, "failed to launch managed process", "executable",
                          "Check interpreter path, script path, and permissions.");
        return result;
    }
    if (pid == 0) {
        if (!process::detail::isolate_child()) _exit(126);
        if (::dup2(stdin_pipe[0], STDIN_FILENO) < 0 || ::dup2(stdout_pipe[1], STDOUT_FILENO) < 0 ||
            ::dup2(stderr_pipe[1], STDERR_FILENO) < 0)
            _exit(126);
        ::close(stdin_pipe[0]);
        ::close(stdin_pipe[1]);
        ::close(stdout_pipe[0]);
        ::close(stdout_pipe[1]);
        ::close(stderr_pipe[0]);
        ::close(stderr_pipe[1]);
        if (::chdir(working_directory.c_str()) != 0) _exit(126);

        ::execve(spec.executable.c_str(), argv.data(), envp.data());
        _exit(127);
    }

    if (!process::detail::bind_child(pid)) (void)::kill(pid, SIGKILL);
    ::close(stdin_pipe[0]);
    ::close(stdout_pipe[1]);
    ::close(stderr_pipe[1]);
    std::atomic<bool> stop_readers{false};
    std::thread stdout_thread;
    std::thread stderr_thread;
    try {
        stdout_thread = std::thread(read_posix_fd, stdout_pipe[0], spec.max_stdout_bytes,
                                    std::ref(result.stdout_text), std::ref(result.stdout_truncated),
                                    std::cref(stop_readers));
        stderr_thread = std::thread(read_posix_fd, stderr_pipe[0], spec.max_stderr_bytes,
                                    std::ref(result.stderr_text), std::ref(result.stderr_truncated),
                                    std::cref(stop_readers));
    } catch (...) {
        if (!stdout_thread.joinable()) ::close(stdout_pipe[0]);
        if (!stderr_thread.joinable()) ::close(stderr_pipe[0]);
        ::close(stdin_pipe[1]);
        int failed_status = 0;
        const bool tree_cleaned = process::detail::terminate_tree(pid);
        if (!process::detail::reap_child(pid, failed_status) || !tree_cleaned)
            worker_permit.mark_cleanup_failed();
        stop_readers.store(true);
        if (stdout_thread.joinable()) stdout_thread.join();
        if (stderr_thread.joinable()) stderr_thread.join();
        result.status = process_error(
            ErrorCode::kResourceExhausted, "failed to create managed process I/O threads",
            "stdio.threads", "Release host thread resources before starting another worker.");
        return result;
    }

    const auto deadline = execution_deadline;
    (void)process::detail::write_pipe(stdin_pipe[1], stdin_payload, deadline, cancellation);
    ::close(stdin_pipe[1]);

    int child_status = 0;
    while (true) {
        const pid_t waited = ::waitpid(pid, &child_status, WNOHANG);
        if (waited == pid) break;
        if (waited < 0 && errno == EINTR) continue;
        if (waited < 0) {
            result.status = process_error(
                ErrorCode::kIoError, "failed while waiting for managed process", "process",
                "Retry the worker or inspect the operating system process state.");
            break;
        }
        if (cancellation.is_cancelled() || std::chrono::steady_clock::now() >= deadline) {
            result.timed_out = !cancellation.is_cancelled();
            (void)process::detail::terminate_tree(pid);
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    if (!process::detail::terminate_tree(pid) || !process::detail::reap_child(pid, child_status)) {
        worker_permit.mark_cleanup_failed();
        result.status = process_error(
            ErrorCode::kIoError, "managed process tree cleanup failed", "process_tree",
            "Inspect owned process tree and operating system diagnostics.");
    }
    stop_readers.store(true);
    if (WIFEXITED(child_status)) {
        result.exit_code = WEXITSTATUS(child_status);
    } else if (WIFSIGNALED(child_status)) {
        result.exit_code = 128 + WTERMSIG(child_status);
    }
    if (stdout_thread.joinable()) stdout_thread.join();
    if (stderr_thread.joinable()) stderr_thread.join();
#endif

    return result;
}
}  // namespace openocean::process
