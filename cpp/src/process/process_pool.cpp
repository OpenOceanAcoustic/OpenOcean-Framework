#include "openocean/process/process_pool.hpp"
#include "openocean/process/process_lifecycle.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <condition_variable>
#include <deque>
#include <fstream>
#include <iomanip>
#include <limits>
#include <mutex>
#include <numeric>
#include <iterator>
#include <sstream>
#include <set>
#include <thread>
#include <utility>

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

namespace openocean::process {

namespace {

using Json = nlohmann::json;
constexpr std::chrono::milliseconds kMaxTimeout{24LL * 60LL * 60LL * 1000LL};

[[nodiscard]] Status process_error(ErrorCode code,
                                   std::string message,
                                   std::string field_path,
                                   std::string suggestion) {
    return Status::Error(code,
                         std::move(message),
                         "process.pool",
                         {},
                         {},
                         std::move(field_path),
                         std::move(suggestion));
}

[[nodiscard]] bool contains_nul(std::string_view value) noexcept {
    return value.find('\0') != std::string_view::npos;
}

[[nodiscard]] bool path_has_parent_ref(const std::filesystem::path& path) {
    return std::any_of(path.begin(), path.end(), [](const auto& part) {
        return part == "..";
    });
}

[[nodiscard]] std::string safe_token(std::string_view value) {
    std::string token;
    token.reserve(value.size());
    for (const auto ch : value) {
        const bool ok = (ch >= 'a' && ch <= 'z') ||
                        (ch >= 'A' && ch <= 'Z') ||
                        (ch >= '0' && ch <= '9');
        token.push_back(ok ? ch : '_');
    }
    if (token.empty()) token = "worker";
    if (token.size() > 24U) {
        std::uint64_t hash = 1469598103934665603ULL;
        for (const auto ch : value) {
            hash ^= static_cast<std::uint8_t>(ch);
            hash *= 1099511628211ULL;
        }
        std::ostringstream out;
        out << "key-" << std::hex << std::setw(16) << std::setfill('0') << hash;
        token = out.str();
    }
    return token;
}

[[nodiscard]] std::filesystem::path normalized_absolute(std::filesystem::path path) {
    std::error_code ec;
    auto absolute = path.is_absolute() ? std::move(path)
                                       : std::filesystem::absolute(path, ec);
    if (ec) return {};
    return absolute.lexically_normal();
}

[[nodiscard]] bool path_inside_root(const std::filesystem::path& candidate,
                                    const std::filesystem::path& root) {
    const auto normalized_candidate = normalized_absolute(candidate);
    const auto normalized_root = normalized_absolute(root);
    if (normalized_candidate.empty() || normalized_root.empty()) return false;
    auto cand_it = normalized_candidate.begin();
    auto root_it = normalized_root.begin();
    for (; root_it != normalized_root.end(); ++root_it, ++cand_it) {
        if (cand_it == normalized_candidate.end() || *cand_it != *root_it) return false;
    }
    return true;
}

[[nodiscard]] bool supported_process_protocol(std::string_view protocol) noexcept {
    return protocol == kProcessWorkerProtocol ||
           protocol == kProcessWorkerProtocolV2 ||
           protocol == kProcessWorkerProtocolV3 ||
           protocol == kProcessWorkerProtocolV4;
}

#ifdef _WIN32
[[nodiscard]] std::string quote_windows_arg(std::string_view arg) {
    std::string out = "\"";
    for (const char ch : arg) {
        if (ch == '"' || ch == '\\') out.push_back('\\');
        out.push_back(ch);
    }
    out.push_back('"');
    return out;
}

[[nodiscard]] std::string build_command_line(const ProcessWorkerSpec& spec) {
    std::string command = quote_windows_arg(spec.executable.string());
    for (const auto& arg : spec.arguments) {
        command.push_back(' ');
        command += quote_windows_arg(arg);
    }
    return command;
}

[[nodiscard]] std::vector<char> build_windows_environment(
    const std::unordered_map<std::string, std::string>& overrides) {
    std::map<std::string, std::string> merged;
    LPCH current = GetEnvironmentStringsA();
    if (current != nullptr) {
        for (const char* entry = current; *entry != '\0'; entry += std::strlen(entry) + 1U) {
            const std::string text(entry);
            const auto separator = text.find('=', text.starts_with('=') ? 1U : 0U);
            if (separator != std::string::npos) {
                merged[text.substr(0, separator)] = text.substr(separator + 1U);
            }
        }
        FreeEnvironmentStringsA(current);
    }
    for (const auto& [key, value] : overrides) merged[key] = value;
    std::vector<char> block;
    for (const auto& [key, value] : merged) {
        const auto entry = key + "=" + value;
        block.insert(block.end(), entry.begin(), entry.end());
        block.push_back('\0');
    }
    block.push_back('\0');
    return block;
}
#endif

#ifndef _WIN32
[[nodiscard]] std::vector<std::string> build_posix_environment(
    const std::unordered_map<std::string, std::string>& overrides) {
    std::map<std::string, std::string> merged;
    for (char** env = environ; env != nullptr && *env != nullptr; ++env) {
        std::string entry(*env);
        const auto pos = entry.find('=');
        if (pos == std::string::npos) continue;
        merged[entry.substr(0, pos)] = entry.substr(pos + 1U);
    }
    for (const auto& [key, value] : overrides) merged[key] = value;

    std::vector<std::string> owned;
    owned.reserve(merged.size());
    for (const auto& [key, value] : merged) {
        auto entry = key;
        entry += '=';
        entry += value;
        owned.push_back(std::move(entry));
    }
    return owned;
}
#endif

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

void read_windows_stream(HANDLE handle,
                         std::size_t max_bytes,
                         bool split_lines,
                         std::deque<std::string>& lines,
                         std::string& text,
                         bool& truncated,
                         bool& closed,
                         std::mutex& mutex,
                         std::condition_variable& cv, const std::atomic<bool>& stop) {
    std::array<char, 256> buffer{};
    std::string current;
    DWORD read_count = 0;
    auto drain_deadline = std::chrono::steady_clock::time_point::max();
    while (process::detail::wait_readable_bounded(handle, stop, drain_deadline) && ReadFile(handle, buffer.data(), static_cast<DWORD>(buffer.size()), &read_count, nullptr) &&
           read_count > 0U) {
        std::lock_guard<std::mutex> lock(mutex);
        for (DWORD i = 0; i < read_count; ++i) {
            const char ch = buffer[static_cast<std::size_t>(i)];
            if (split_lines) {
                if (ch == '\n') {
                    if (!current.empty() && current.back() == '\r') current.pop_back();
                    const auto queued_bytes = std::accumulate(lines.begin(), lines.end(), current.size(),
                        [](std::size_t total, const std::string& queued) { return total + queued.size() + 1U; });
                    if (lines.size() >= 64U || queued_bytes > max_bytes) truncated = true;
                    else lines.push_back(std::move(current));
                    current.clear();
                    cv.notify_all();
                } else if (current.size() < max_bytes) {
                    current.push_back(ch);
                } else {
                    truncated = true;
                    cv.notify_all();
                }
            } else if (text.size() < max_bytes) {
                text.push_back(ch);
            } else {
                truncated = true;
            }
        }
    }
    if (split_lines && !current.empty()) {
        std::lock_guard<std::mutex> lock(mutex);
        lines.push_back(std::move(current));
        cv.notify_all();
    }
    {
        std::lock_guard<std::mutex> lock(mutex);
        closed = true;
    }
    cv.notify_all();
}
#else
void read_posix_stream(int fd,
                       std::size_t max_bytes,
                       bool split_lines,
                       std::deque<std::string>& lines,
                       std::string& text,
                       bool& truncated,
                       bool& closed,
                       std::mutex& mutex,
                       std::condition_variable& cv, const std::atomic<bool>& stop) {
    std::array<char, 256> buffer{};
    std::string current;
    auto drain_deadline = std::chrono::steady_clock::time_point::max();
    while (process::detail::wait_readable_bounded(fd, stop, drain_deadline)) {
        const ssize_t read_count = ::read(fd, buffer.data(), buffer.size());
        if (read_count <= 0) break;
        std::lock_guard<std::mutex> lock(mutex);
        for (ssize_t i = 0; i < read_count; ++i) {
            const char ch = buffer[static_cast<std::size_t>(i)];
            if (split_lines) {
                if (ch == '\n') {
                    if (!current.empty() && current.back() == '\r') current.pop_back();
                    const auto queued_bytes = std::accumulate(lines.begin(), lines.end(), current.size(),
                        [](std::size_t total, const std::string& queued) { return total + queued.size() + 1U; });
                    if (lines.size() >= 64U || queued_bytes > max_bytes) truncated = true;
                    else lines.push_back(std::move(current));
                    current.clear();
                    cv.notify_all();
                } else if (current.size() < max_bytes) {
                    current.push_back(ch);
                } else {
                    truncated = true;
                    cv.notify_all();
                }
            } else if (text.size() < max_bytes) {
                text.push_back(ch);
            } else {
                truncated = true;
            }
        }
    }
    if (split_lines && !current.empty()) {
        std::lock_guard<std::mutex> lock(mutex);
        lines.push_back(std::move(current));
        cv.notify_all();
    }
    {
        std::lock_guard<std::mutex> lock(mutex);
        closed = true;
    }
    cv.notify_all();
    ::close(fd);
}
#endif

struct WorkerBudgetState {
    explicit WorkerBudgetState(std::size_t limit) { stats.max_workers = limit; }
    struct Waiter { std::uint64_t ticket; const void* owner; };
    std::mutex mutex;
    std::condition_variable cv;
    ProcessWorkerBudgetStats stats;
    std::deque<Waiter> waiters;
    std::uint64_t next_ticket = 0;
    const void* last_owner = nullptr;
    std::map<const void*, std::function<bool()>> reclaimers;
};

struct WorkerBudgetPermit {
    explicit WorkerBudgetPermit(std::shared_ptr<WorkerBudgetState> state_in)
        : state(std::move(state_in)) {}
    ~WorkerBudgetPermit() {
        std::lock_guard lock(state->mutex);
        if (release_allowed) --state->stats.active_workers;
        else ++state->stats.cleanup_failures;
        state->cv.notify_all();
    }
    std::shared_ptr<WorkerBudgetState> state;
    bool release_allowed = true;
};

class PersistentProcessWorker {
public:
    PersistentProcessWorker(ProcessWorkerSpec spec,
                            ProcessPoolKey key,
                            std::string worker_id,
                            std::filesystem::path worker_dir,
                            std::shared_ptr<void> budget_permit,
                            concurrency::CancellationToken owner_shutdown)
        : spec_(std::move(spec)),
          key_(std::move(key)),
          worker_id_(std::move(worker_id)),
          worker_dir_(std::move(worker_dir)), budget_permit_(std::move(budget_permit)), owner_shutdown_(std::move(owner_shutdown)) {}

    ~PersistentProcessWorker() { shutdown(); }

    PersistentProcessWorker(const PersistentProcessWorker&) = delete;
    PersistentProcessWorker& operator=(const PersistentProcessWorker&) = delete;

    [[nodiscard]] Status start(const concurrency::CancellationToken& cancellation = {}) {
        std::error_code ec;
        std::filesystem::create_directories(worker_dir_, ec);
        if (ec || !path_inside_root(worker_dir_, spec_.pool_root)) {
            return process_error(ErrorCode::kIoError,
                                 "process worker directory cannot be created safely",
                                 "pool_root",
                                 "Use a writable pool root and generated worker directory.");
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
            return process_error(ErrorCode::kIoError,
                                 "failed to create process worker pipes",
                                 "stdio",
                                 "Check operating system pipe resources.");
        }

        UniqueHandle stdin_read(stdin_read_raw);
        stdin_write_ = UniqueHandle(stdin_write_raw);
        stdout_read_ = UniqueHandle(stdout_read_raw);
        UniqueHandle stdout_write(stdout_write_raw);
        stderr_read_ = UniqueHandle(stderr_read_raw);
        UniqueHandle stderr_write(stderr_write_raw);
        SetHandleInformation(stdin_write_.get(), HANDLE_FLAG_INHERIT, 0);
        SetHandleInformation(stdout_read_.get(), HANDLE_FLAG_INHERIT, 0);
        SetHandleInformation(stderr_read_.get(), HANDLE_FLAG_INHERIT, 0);

        STARTUPINFOEXA startup_info{};
        startup_info.StartupInfo.cb = sizeof(STARTUPINFOEXA);
        startup_info.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
        startup_info.StartupInfo.hStdInput = stdin_read.get();
        startup_info.StartupInfo.hStdOutput = stdout_write.get();
        startup_info.StartupInfo.hStdError = stderr_write.get();

        process::detail::InheritedHandles inherited({stdin_read.get(), stdout_write.get(), stderr_write.get()});
        if (!inherited.valid()) return process_error(ErrorCode::kIoError,
            "failed to restrict worker handle inheritance", "stdio",
            "Check Windows process attribute support and handle permissions.");
        startup_info.lpAttributeList = inherited.get();
        PROCESS_INFORMATION process_info{};
        auto command_line = build_command_line(spec_);
        std::vector<char> command_buffer(command_line.begin(), command_line.end());
        command_buffer.push_back('\0');
        std::string executable = spec_.executable.string();
        std::string working_directory = worker_dir_.string();
        auto environment_block = build_windows_environment(spec_.environment);
        const BOOL created = CreateProcessA(executable.c_str(),
                                            command_buffer.data(),
                                            nullptr,
                                            nullptr,
                                            TRUE,
                                            CREATE_NO_WINDOW | CREATE_SUSPENDED | EXTENDED_STARTUPINFO_PRESENT,
                                            environment_block.data(),
                                            working_directory.c_str(),
                                            &startup_info.StartupInfo,
                                            &process_info);
        stdin_read.reset();
        stdout_write.reset();
        stderr_write.reset();
        if (!created) {
            return process_error(ErrorCode::kIoError,
                                 "failed to launch process worker",
                                 "executable",
                                 "Check executable path, arguments, and permissions.");
        }
        process_handle_ = UniqueHandle(process_info.hProcess);
        thread_handle_ = UniqueHandle(process_info.hThread);
        process_id_ = static_cast<std::uint64_t>(process_info.dwProcessId);

        if (!process_job_.bind_and_resume(process_handle_.get(), thread_handle_.get())) {
            return process_error(ErrorCode::kIoError,
                "failed to isolate process worker tree", "process_tree",
                "Check Job Object permissions and nesting restrictions.");
        }

        stdout_thread_ = std::thread(read_windows_stream,
                                     stdout_read_.get(),
                                     spec_.max_message_bytes,
                                     true,
                                     std::ref(stdout_lines_),
                                     std::ref(stdout_unused_text_),
                                     std::ref(stdout_truncated_),
                                     std::ref(stdout_closed_),
                                     std::ref(io_mutex_),
                                     std::ref(line_cv_), std::cref(stop_readers_));
        stderr_thread_ = std::thread(read_windows_stream,
                                     stderr_read_.get(),
                                     spec_.max_stderr_bytes,
                                     false,
                                     std::ref(stderr_unused_lines_),
                                     std::ref(stderr_text_),
                                     std::ref(stderr_truncated_),
                                     std::ref(stderr_closed_),
                                     std::ref(stderr_mutex_),
                                     std::ref(stderr_cv_), std::cref(stop_readers_));
#else
        int stdin_pipe[2] = {-1, -1};
        int stdout_pipe[2] = {-1, -1};
        int stderr_pipe[2] = {-1, -1};
        if (process::detail::create_pipe(stdin_pipe) != 0 || process::detail::create_pipe(stdout_pipe) != 0 || process::detail::create_pipe(stderr_pipe) != 0) {
            if (stdin_pipe[0] >= 0) ::close(stdin_pipe[0]);
            if (stdin_pipe[1] >= 0) ::close(stdin_pipe[1]);
            if (stdout_pipe[0] >= 0) ::close(stdout_pipe[0]);
            if (stdout_pipe[1] >= 0) ::close(stdout_pipe[1]);
            if (stderr_pipe[0] >= 0) ::close(stderr_pipe[0]);
            if (stderr_pipe[1] >= 0) ::close(stderr_pipe[1]);
            return process_error(ErrorCode::kIoError,
                                 "failed to create process worker pipes",
                                 "stdio",
                                 "Check operating system pipe resources.");
        }
        const pid_t pid = ::fork();
        if (pid < 0) {
            ::close(stdin_pipe[0]);
            ::close(stdin_pipe[1]);
            ::close(stdout_pipe[0]);
            ::close(stdout_pipe[1]);
            ::close(stderr_pipe[0]);
            ::close(stderr_pipe[1]);
            return process_error(ErrorCode::kIoError,
                                 "failed to launch process worker",
                                 "executable",
                                 "Check executable path and permissions.");
        }
        if (pid == 0) {
        if (!process::detail::isolate_child()) _exit(126);
            if (::dup2(stdin_pipe[0], STDIN_FILENO) < 0 ||
                ::dup2(stdout_pipe[1], STDOUT_FILENO) < 0 ||
                ::dup2(stderr_pipe[1], STDERR_FILENO) < 0) _exit(126);
            ::close(stdin_pipe[0]);
            ::close(stdin_pipe[1]);
            ::close(stdout_pipe[0]);
            ::close(stdout_pipe[1]);
            ::close(stderr_pipe[0]);
            ::close(stderr_pipe[1]);
            if (::chdir(worker_dir_.c_str()) != 0) _exit(126);

            std::vector<std::string> owned_args;
            owned_args.reserve(spec_.arguments.size() + 1U);
            owned_args.push_back(spec_.executable.string());
            owned_args.insert(owned_args.end(), spec_.arguments.begin(), spec_.arguments.end());
            std::vector<char*> argv;
            argv.reserve(owned_args.size() + 1U);
            std::transform(owned_args.begin(), owned_args.end(), std::back_inserter(argv),
                [](std::string& arg) { return arg.data(); });
            argv.push_back(nullptr);

            auto owned_env = build_posix_environment(spec_.environment);
            std::vector<char*> envp;
            envp.reserve(owned_env.size() + 1U);
            std::transform(owned_env.begin(), owned_env.end(), std::back_inserter(envp),
                [](std::string& entry) { return entry.data(); });
            envp.push_back(nullptr);
            ::execve(spec_.executable.c_str(), argv.data(), envp.data());
            _exit(127);
        }
        if (!process::detail::bind_child(pid)) (void)::kill(pid, SIGKILL);
        process_id_ = static_cast<std::uint64_t>(pid);
        stdin_fd_ = stdin_pipe[1];
        ::close(stdin_pipe[0]);
        ::close(stdout_pipe[1]);
        ::close(stderr_pipe[1]);
        stdout_thread_ = std::thread(read_posix_stream,
                                     stdout_pipe[0],
                                     spec_.max_message_bytes,
                                     true,
                                     std::ref(stdout_lines_),
                                     std::ref(stdout_unused_text_),
                                     std::ref(stdout_truncated_),
                                     std::ref(stdout_closed_),
                                     std::ref(io_mutex_),
                                     std::ref(line_cv_), std::cref(stop_readers_));
        stderr_thread_ = std::thread(read_posix_stream,
                                     stderr_pipe[0],
                                     spec_.max_stderr_bytes,
                                     false,
                                     std::ref(stderr_unused_lines_),
                                     std::ref(stderr_text_),
                                     std::ref(stderr_truncated_),
                                     std::ref(stderr_closed_),
                                     std::ref(stderr_mutex_),
                                     std::ref(stderr_cv_), std::cref(stop_readers_));
#endif
        alive_ = true;
        auto init = transact("init", worker_id_ + ":init", worker_id_, worker_id_,
                             Json::object(), spec_.init_timeout, cancellation);
        if (!init.ok()) {
            kill();
            return init.status;
        }
        return Status::Ok();
    }

    [[nodiscard]] bool alive() const noexcept { return alive_; }
    [[nodiscard]] const std::string& worker_id() const noexcept { return worker_id_; }
    [[nodiscard]] std::uint64_t process_id() const noexcept { return process_id_; }
    [[nodiscard]] std::size_t request_count() const noexcept { return request_count_; }
    [[nodiscard]] std::filesystem::file_time_type last_used() const noexcept { return last_used_; }

    [[nodiscard]] ProcessRunResult run(const ProcessRunRequest& request, bool reused) {
        ProcessRunResult result;
        result.request_id = request.request_id;
        result.worker_id = worker_id_;
        result.process_id = process_id_;
        result.reused_worker = reused;
        if ((request.cancellation.is_cancelled() || owner_shutdown_.is_cancelled())) {
            result.status = process_error(ErrorCode::kCancelled, "worker request cancelled",
                "cancellation", "Start a new run to execute this worker.");
            return result;
        }
        if (!alive_) {
            result.status = process_error(ErrorCode::kRuntimeError,
                                          "process worker is not alive",
                                          "worker",
                                          "Acquire a fresh worker lease.");
            result.worker_destroyed = true;
            return result;
        }
        if (request.request_id.empty() || contains_nul(request.request_id)) {
            result.status = process_error(ErrorCode::kInvalidArgument,
                                          "process worker request_id is invalid",
                                          "request_id",
                                          "Use a non-empty request id without NUL bytes.");
            return result;
        }
        const auto payload = Json::parse(request.payload_json, nullptr, false);
        if (payload.is_discarded()) {
            result.status = process_error(ErrorCode::kJsonSyntax,
                                          "process worker payload is not valid JSON",
                                          "payload_json",
                                          "Send a UTF-8 JSON payload string.");
            return result;
        }
        const auto timeout = request.timeout > std::chrono::milliseconds::zero()
                                 ? request.timeout
                                 : spec_.run_timeout;
        const bool simulation_command = request.command == "sim_init" ||
            request.command == "sim_activate" || request.command == "sim_checkpoint" ||
            request.command == "sim_restore" || request.command == "sim_finalize";
        if (request.command != "run" &&
            (spec_.protocol_version != kProcessWorkerProtocolV4 || !simulation_command)) {
            result.status = process_error(ErrorCode::kPluginVersionMismatch,
                                          "process worker command is unsupported by this protocol",
                                          "command",
                                          "Use run for v1-v3 or a sim_* command with process_worker.v4.");
            return result;
        }
        if (request.run_id.empty() || contains_nul(request.run_id)) {
            result.status = process_error(ErrorCode::kInvalidArgument,
                                          "process worker run_id is invalid",
                                          "run_id",
                                          "Use a non-empty stable run id without NUL bytes.");
            return result;
        }
        if (request.node_id.empty() || contains_nul(request.node_id)) {
            result.status = process_error(ErrorCode::kInvalidArgument,
                                          "process worker node_id is invalid",
                                          "node_id",
                                          "Use a non-empty node id without NUL bytes.");
            return result;
        }
        auto response = transact(request.command, request.request_id,
                                 request.run_id, request.node_id, payload, timeout, request.cancellation);
        result.stderr_text = stderr_snapshot();
        result.request_index = request_count_;
        if (!response.ok()) {
            result.status = response.status;
            result.worker_destroyed = true;
            return result;
        }
        if (stderr_truncated()) {
            result.status = process_error(ErrorCode::kResourceExhausted,
                                          "process worker stderr exceeds max_stderr_bytes",
                                          "max_stderr_bytes",
                                          "Reduce worker diagnostics or raise the audited stderr limit.");
            kill();
            result.worker_destroyed = true;
            return result;
        }
        ++request_count_;
        result.request_index = request_count_;
        result.payload_json = response.payload_json;
        result.status = Status::Ok();
        last_used_ = std::filesystem::file_time_type::clock::now();
        return result;
    }

    [[nodiscard]] bool reset(std::chrono::milliseconds timeout) {
        auto response = transact("reset", worker_id_ + ":reset", worker_id_, worker_id_,
                                 Json::object(), timeout);
        if (!response.ok()) {
            kill();
            return false;
        }
        return true;
    }

    [[nodiscard]] bool health(std::chrono::milliseconds timeout) {
        auto response = transact("health", worker_id_ + ":health", worker_id_, worker_id_,
                                 Json::object(), timeout);
        if (!response.ok()) {
            kill();
            return false;
        }
        return true;
    }

    void shutdown() noexcept {
        try {
            if (alive_) {
                (void)transact("shutdown", worker_id_ + ":shutdown", worker_id_, worker_id_,
                               Json::object(), spec_.control_timeout);
            }
        } catch (...) {
            // Shutdown is best effort; allocation/protocol exceptions must still
            // reach process-tree cleanup even if the exchange cannot finish.
            kill();
            return;
        }
        kill();
    }

    void kill() noexcept {
        if (!alive_) return;
        alive_ = false;
        bool cleaned = true;
#ifdef _WIN32
        if (process_handle_.valid()) {
            cleaned = process_job_.terminate(process_handle_.get());
        }

        stdin_write_.reset();

#else
        if (process_id_ != 0U) {
            cleaned = process::detail::terminate_tree(static_cast<pid_t>(process_id_));
            int status = 0;
            cleaned = process::detail::reap_child(static_cast<pid_t>(process_id_), status) && cleaned;
        }
        if (stdin_fd_ >= 0) {
            ::close(stdin_fd_);
            stdin_fd_ = -1;
        }
#endif
        stop_readers_.store(true);
        if (stdout_thread_.joinable()) stdout_thread_.join();
        if (stderr_thread_.joinable()) stderr_thread_.join();
#ifdef _WIN32
        stdout_read_.reset();
        stderr_read_.reset();
#endif
        if (budget_permit_) {
            std::static_pointer_cast<WorkerBudgetPermit>(budget_permit_)->release_allowed =
                std::static_pointer_cast<WorkerBudgetPermit>(budget_permit_)->release_allowed && cleaned;
            budget_permit_.reset();
        }
        std::error_code ec;
        std::filesystem::remove_all(worker_dir_, ec);
    }

private:
    struct TransactionResult {
        Status status = Status::Ok();
        std::string payload_json;
        [[nodiscard]] bool ok() const noexcept { return status.ok(); }
    };

    [[nodiscard]] Status send_control_response(const std::string& kind,
                                               const std::string& request_id,
                                               bool ok,
                                               const Json& payload,
                                               std::string message = {}) {
        Json response;
        response["protocol"] = spec_.protocol_version;
        response["kind"] = kind;
        response["request_id"] = request_id;
        response["ok"] = ok;
        response["payload"] = payload;
        if (!message.empty()) response["message"] = std::move(message);
        return write_line(response.dump() + "\n");
    }

    [[nodiscard]] Status handle_alloc_request(const Json& response,
                                               const std::string& request_id) {
        if (spec_.protocol_version != kProcessWorkerProtocolV2 &&
            spec_.protocol_version != kProcessWorkerProtocolV3 &&
            spec_.protocol_version != kProcessWorkerProtocolV4) {
            return process_error(ErrorCode::kPluginVersionMismatch,
                                 "process worker allocation messages require a shared-artifact protocol",
                                 "protocol",
                                 "Use openocean.process_worker.v2 or v3 for shared artifacts.");
        }
        if (spec_.shared_artifacts == nullptr) {
            return process_error(ErrorCode::kInvalidArgument,
                                 "process worker requested shared artifact without a store",
                                 "shared_artifacts",
                                 "Attach SharedArtifactStore to ProcessWorkerSpec.");
        }
        const auto payload = response.value("payload", Json::object());
        if (payload.value("shared_layout", "") != artifact::kSharedArtifactLayoutVersion) {
            return process_error(ErrorCode::kPluginVersionMismatch,
                "worker shared artifact layout was not negotiated", "shared_layout",
                "Declare openocean.shared.v2 in the allocation request or use file transport.");
        }
        artifact::SharedArtifactAllocationRequest request;
        request.run_id = payload.value("run_id", "");
        request.node_id = payload.value("node_id", "");
        request.artifact_id = payload.value("artifact_id", "");
        request.schema_id = payload.value("schema_id", "");
        request.schema_version = payload.value("schema_version", "1");
        request.media_type = payload.value("media_type", "application/octet-stream");
        request.producer_plugin_id = payload.value("producer_plugin_id", key_.plugin_id);
        request.producer_plugin_version = payload.value("producer_plugin_version", key_.plugin_version);
        request.bytes = payload.value("bytes", std::size_t{0});
        request.dtype = payload.value("dtype", "");
        request.layout = payload.value("layout", "row_major");
        request.ephemeral = payload.value("ephemeral", true);
        if (const auto shape_it = payload.find("shape");
            shape_it != payload.end() && shape_it->is_array()) {
            for (const auto& dim : *shape_it) {
                if (dim.is_number_unsigned()) request.shape.push_back(dim.get<std::uint64_t>());
            }
        }

        auto allocated = spec_.shared_artifacts->allocate(request);
        if (allocated.is_error()) {
            auto status = allocated.status();
            (void)send_control_response("alloc_response",
                                        request_id,
                                        false,
                                        Json::object(),
                                        status.message());
            return status;
        }
        pending_artifact_leases_.insert(allocated.value().lease_id);

        Json descriptor = Json::parse(
            artifact::artifact_descriptor_to_json(allocated.value().descriptor),
            nullptr,
            false);
        Json payload_out{
            {"lease_id", allocated.value().lease_id},
            {"shared_name", allocated.value().shared_name},
            {"shared_layout", artifact::kSharedArtifactLayoutVersion},
            {"bytes", allocated.value().bytes},
            {"descriptor", descriptor},
        };
        return send_control_response("alloc_response",
                                     request_id,
                                     true,
                                     payload_out);
    }

    [[nodiscard]] Status handle_artifact_commit(const Json& response,
                                                 const std::string& request_id) {
        if (spec_.protocol_version != kProcessWorkerProtocolV2 &&
            spec_.protocol_version != kProcessWorkerProtocolV3 &&
            spec_.protocol_version != kProcessWorkerProtocolV4) {
            return process_error(ErrorCode::kPluginVersionMismatch,
                                 "process worker commit messages require a shared-artifact protocol",
                                 "protocol",
                                 "Use openocean.process_worker.v2 or v3 for shared artifacts.");
        }
        if (spec_.shared_artifacts == nullptr) {
            return process_error(ErrorCode::kInvalidArgument,
                                 "process worker committed shared artifact without a store",
                                 "shared_artifacts",
                                 "Attach SharedArtifactStore to ProcessWorkerSpec.");
        }
        const auto payload = response.value("payload", Json::object());
        artifact::SharedArtifactCommitRequest commit;
        commit.lease_id = payload.value("lease_id", "");
        commit.digest = payload.value("digest", "");
        commit.bytes_written = payload.value("bytes_written", std::size_t{0});
        auto status = spec_.shared_artifacts->commit(commit);
        if (!status.ok()) {
            (void)send_control_response("artifact_commit_response",
                                        request_id,
                                        false,
                                        Json::object(),
                                        status.message());
            return status;
        }
        pending_artifact_leases_.erase(commit.lease_id);
        auto descriptor = spec_.shared_artifacts->descriptor_for_lease(commit.lease_id);
        Json payload_out;
        if (descriptor.ok()) {
            payload_out["descriptor"] = Json::parse(
                artifact::artifact_descriptor_to_json(descriptor.value()),
                nullptr,
                false);
        }
        return send_control_response("artifact_commit_response",
                                     request_id,
                                     true,
                                     payload_out);
    }

    [[nodiscard]] TransactionResult transact(std::string kind,
                                             const std::string& request_id,
                                             std::string run_id,
                                             std::string node_id,
                                             const Json& payload,
                                             std::chrono::milliseconds timeout,
                                             const concurrency::CancellationToken& cancellation = {}) try {
        struct PendingCleanup {
            PersistentProcessWorker* worker;
            ~PendingCleanup() { worker->release_pending_artifacts(); }
        } pending_cleanup{this};
        TransactionResult result;
        if (timeout <= std::chrono::milliseconds::zero() || timeout > kMaxTimeout) {
            result.status = process_error(ErrorCode::kInvalidArgument,
                                          "process worker timeout is outside allowed bounds",
                                          "timeout",
                                          "Use a positive timeout no larger than 24 hours.");
            return result;
        }
        std::lock_guard<std::mutex> run_lock(run_mutex_);
        Json request;
        request["protocol"] = spec_.protocol_version;
        request["kind"] = std::move(kind);
        request["request_id"] = request_id;
        request["run_id"] = std::move(run_id);
        request["worker_id"] = worker_id_;
        request["node_id"] = std::move(node_id);
        request["payload"] = payload;
        const auto deadline = std::chrono::steady_clock::now() + timeout;
        auto status = write_line(request.dump() + "\n", deadline, cancellation);
        if (!status.ok()) {
            result.status = std::move(status);
            kill();
            return result;
        }
        while (true) {
            if ((cancellation.is_cancelled() || owner_shutdown_.is_cancelled())) {
                result.status = process_error(ErrorCode::kCancelled, "process worker request cancelled",
                    "cancellation", "The owned process tree will be stopped.");
                kill();
                return result;
            }
            const auto remaining = std::chrono::duration_cast<std::chrono::milliseconds>(
                deadline - std::chrono::steady_clock::now());
            if (remaining <= std::chrono::milliseconds::zero()) {
                result.status = process_error(ErrorCode::kTimeout,
                    "process worker request timed out", "timeout",
                    "Kill the worker and retry with a fresh process.");
                kill();
                return result;
            }
            auto line = read_line(remaining, cancellation);
            if (line.is_error()) {
                result.status = line.status();
                kill();
                return result;
            }
            const auto response = Json::parse(line.value(), nullptr, false);
            if (response.is_discarded() || !response.is_object()) {
                result.status = process_error(ErrorCode::kJsonSyntax,
                                              "process worker response is not valid JSON",
                                              "stdout",
                                              "Emit one NDJSON object per request.");
                kill();
                return result;
            }
            if (response.value("protocol", "") != spec_.protocol_version) {
                result.status = process_error(ErrorCode::kPluginVersionMismatch,
                                              "process worker protocol mismatch",
                                              "protocol",
                                              "Use protocol " + spec_.protocol_version + ".");
                kill();
                return result;
            }
            if (response.value("request_id", "") != request_id) {
                result.status = process_error(ErrorCode::kInvalidArgument,
                                              "process worker response request_id mismatch",
                                              "request_id",
                                              "Echo the request_id exactly.");
                kill();
                return result;
            }

            const auto response_kind = response.value("kind", "");
            if (response_kind == "alloc_request") {
                auto alloc_status = handle_alloc_request(response, request_id);
                if (!alloc_status.ok()) {
                    result.status = std::move(alloc_status);
                    kill();
                    return result;
                }
                continue;
            }
            if (response_kind == "artifact_commit") {
                auto commit_status = handle_artifact_commit(response, request_id);
                if (!commit_status.ok()) {
                    result.status = std::move(commit_status);
                    kill();
                    return result;
                }
                continue;
            }
            if (response_kind == "diagnostic") {
                continue;
            }

            if (!pending_artifact_leases_.empty()) {
                result.status = process_error(
                    ErrorCode::kMissingDependency,
                    "process worker returned before committing allocated artifacts",
                    "artifact_commit",
                    "Commit every framework allocation before returning run_result.");
                kill();
                return result;
            }

            if (!response.value("ok", false)) {
                result.status = process_error(ErrorCode::kPluginError,
                                              response.value("message", "process worker returned ok=false"),
                                              "response.ok",
                                              "Inspect worker diagnostics and stderr.");
                kill();
                return result;
            }
            result.payload_json = response.contains("payload") ? response["payload"].dump()
                                                               : Json::object().dump();
            return result;
        }
    } catch (const Json::exception&) {
        kill();
        TransactionResult result;
        result.status = process_error(ErrorCode::kTypeMismatch,
            "process worker response contains a field with an invalid type", "response",
            "Emit the declared protocol field types; the worker was destroyed.");
        return result;
    }

    [[nodiscard]] Status write_line(const std::string& line,
        std::chrono::steady_clock::time_point deadline = std::chrono::steady_clock::time_point::max(),
        const concurrency::CancellationToken& cancellation = {}) {
        if (line.size() > spec_.max_message_bytes) {
            return process_error(ErrorCode::kResourceExhausted,
                                 "process worker request exceeds max_message_bytes",
                                 "max_message_bytes",
                                 "Reduce payload size or use artifact references.");
        }
#ifdef _WIN32
        const auto write_deadline = std::min(deadline, std::chrono::steady_clock::now() + spec_.control_timeout);
        std::atomic<bool> done{false};
        bool ok = false;
        std::thread writer([&] {
            DWORD written = 0;
            ok = WriteFile(stdin_write_.get(), line.data(), static_cast<DWORD>(line.size()),
                           &written, nullptr) && written == line.size();
            done.store(true);
        });
        while (!done.load() && !(cancellation.is_cancelled() || owner_shutdown_.is_cancelled()) &&
               std::chrono::steady_clock::now() < write_deadline)
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        const bool interrupted = !done.load();
        if (interrupted) {
            // Only this job inherits the read end. Killing the complete job
            // breaks a blocked synchronous WriteFile, including descendants.
            if (!process_job_.terminate(process_handle_.get()) && budget_permit_)
                std::static_pointer_cast<WorkerBudgetPermit>(budget_permit_)->release_allowed = false;
        }
        writer.join();
        if (interrupted || !ok) return process_error(
            (cancellation.is_cancelled() || owner_shutdown_.is_cancelled()) ? ErrorCode::kCancelled :
                (interrupted ? ErrorCode::kTimeout : ErrorCode::kIoError),
            "failed or timed out writing process worker stdin", "stdin",
            "Restart the worker and retry.");

#else
        if (!process::detail::write_pipe(stdin_fd_, line,
                std::min(deadline, std::chrono::steady_clock::now() + spec_.control_timeout), cancellation, owner_shutdown_)) {
            return process_error((cancellation.is_cancelled() || owner_shutdown_.is_cancelled()) ? ErrorCode::kCancelled : ErrorCode::kIoError,
                "failed or timed out writing process worker stdin", "stdin",
                "Restart the worker and retry.");
        }
#endif
        return Status::Ok();
    }

    [[nodiscard]] Result<std::string> read_line(std::chrono::milliseconds timeout,
        const concurrency::CancellationToken& cancellation) {
        const auto deadline = std::chrono::steady_clock::now() + timeout;
        std::unique_lock<std::mutex> lock(io_mutex_);
        while (stdout_lines_.empty() && !stdout_truncated_ && !stdout_closed_) {
            if ((cancellation.is_cancelled() || owner_shutdown_.is_cancelled())) return Result<std::string>::Error(process_error(
                ErrorCode::kCancelled, "process worker request cancelled", "cancellation",
                "The owned process tree will be stopped."));
            (void)line_cv_.wait_for(lock, std::chrono::milliseconds(20));
            if (std::chrono::steady_clock::now() >= deadline) {
                return Result<std::string>::Error(process_error(
                    ErrorCode::kTimeout,
                    "process worker request timed out",
                    "timeout",
                    "Kill the worker and retry with a fresh process."));
            }
        }
        if (stdout_truncated_) {
            return Result<std::string>::Error(process_error(
                ErrorCode::kResourceExhausted,
                "process worker stdout exceeds max_message_bytes",
                "max_message_bytes",
                "Emit one compact NDJSON response or use artifacts."));
        }
        if (stdout_lines_.empty() && stdout_closed_) {
            return Result<std::string>::Error(process_error(
                ErrorCode::kRuntimeError,
                "process worker closed stdout before responding",
                "stdout",
                "Inspect worker crash diagnostics and acquire a fresh worker."));
        }
        auto line = std::move(stdout_lines_.front());
        stdout_lines_.pop_front();
        return Result<std::string>::Ok(std::move(line));
    }

    [[nodiscard]] std::string stderr_snapshot() const {
        std::lock_guard<std::mutex> lock(stderr_mutex_);
        return stderr_text_;
    }

    [[nodiscard]] bool stderr_truncated() const {
        std::lock_guard<std::mutex> lock(stderr_mutex_);
        return stderr_truncated_;
    }

    void release_pending_artifacts() noexcept {
        if (spec_.shared_artifacts != nullptr) {
            for (const auto& lease_id : pending_artifact_leases_) {
                (void)spec_.shared_artifacts->release(lease_id);
            }
        }
        pending_artifact_leases_.clear();
    }

    ProcessWorkerSpec spec_;
    ProcessPoolKey key_;
    std::string worker_id_;
    std::filesystem::path worker_dir_;
    std::shared_ptr<void> budget_permit_;
    concurrency::CancellationToken owner_shutdown_;
    bool alive_ = false;
    std::atomic<bool> stop_readers_{false};
    std::uint64_t process_id_ = 0;
    std::size_t request_count_ = 0;
    std::filesystem::file_time_type last_used_ = std::filesystem::file_time_type::clock::now();
    std::mutex run_mutex_;

    mutable std::mutex io_mutex_;
    std::condition_variable line_cv_;
    std::deque<std::string> stdout_lines_;
    std::string stdout_unused_text_;
    bool stdout_truncated_ = false;
    bool stdout_closed_ = false;

    mutable std::mutex stderr_mutex_;
    std::condition_variable stderr_cv_;
    std::deque<std::string> stderr_unused_lines_;
    std::string stderr_text_;
    bool stderr_truncated_ = false;
    bool stderr_closed_ = false;
    std::set<std::string> pending_artifact_leases_;

    std::thread stdout_thread_;
    std::thread stderr_thread_;

#ifdef _WIN32
    UniqueHandle stdin_write_;
    UniqueHandle stdout_read_;
    UniqueHandle stderr_read_;
    UniqueHandle process_handle_;
    UniqueHandle thread_handle_;
    process::detail::ProcessJob process_job_;
#else
    int stdin_fd_ = -1;
#endif
};

struct PoolBucket {
    std::deque<std::shared_ptr<PersistentProcessWorker>> idle;
    std::size_t total = 0;
};

struct PoolState {
    explicit PoolState(ProcessPoolPolicy policy_in, std::shared_ptr<ProcessWorkerBudget> budget_in)
        : policy(std::move(policy_in)), budget(std::move(budget_in)) {}

    mutable std::mutex mutex;
    std::condition_variable cv;
    ProcessPoolPolicy policy;
    std::shared_ptr<ProcessWorkerBudget> budget;
    const void* budget_owner = nullptr;
    std::map<ProcessPoolKey, PoolBucket> buckets;
    ProcessPoolStats stats;
    bool shutting_down = false;
    concurrency::CancellationTokenSource shutdown_source;
    std::uint64_t next_worker_id = 1;
};

[[nodiscard]] std::shared_ptr<PoolState> state_from(const std::shared_ptr<void>& ptr) {
    return std::static_pointer_cast<PoolState>(ptr);
}

[[nodiscard]] std::shared_ptr<PersistentProcessWorker> worker_from(
    const std::shared_ptr<void>& ptr) {
    return std::static_pointer_cast<PersistentProcessWorker>(ptr);
}

void cleanup_expired_idle_locked(PoolState& state, PoolBucket& bucket) {
    if (state.policy.idle_ttl <= std::chrono::milliseconds::zero()) return;
    const auto now = std::filesystem::file_time_type::clock::now();
    auto it = bucket.idle.begin();
    while (it != bucket.idle.end()) {
        const auto idle_for = std::chrono::duration_cast<std::chrono::milliseconds>(
            now - (*it)->last_used());
        if (idle_for > state.policy.idle_ttl) {
            (*it)->kill();
            it = bucket.idle.erase(it);
            --bucket.total;
            ++state.stats.workers_destroyed;
        } else {
            ++it;
        }
    }
}

void release_worker(const std::shared_ptr<PoolState>& state,
                    const ProcessPoolKey& key,
                    const std::shared_ptr<PersistentProcessWorker>& worker,
                    bool reusable) noexcept {
    if (state == nullptr || worker == nullptr) return;
    bool return_to_pool = reusable && worker->alive();
    if (return_to_pool && state->policy.max_requests_per_worker > 0U &&
        worker->request_count() >= state->policy.max_requests_per_worker) {
        return_to_pool = false;
    }
    try {
        if (return_to_pool && state->policy.reset_after_run) {
            return_to_pool = worker->reset(state->policy.lease_timeout);
        }
        if (return_to_pool) return_to_pool = worker->health(state->policy.lease_timeout);
    } catch (...) {
        // A lease destructor must destroy an unhealthy worker even if encoding
        // the reset/health exchange could not allocate memory.
        return_to_pool = false;
    }

    std::lock_guard<std::mutex> lock(state->mutex);
    if (state->stats.active_leases > 0U) --state->stats.active_leases;
    const auto found = state->buckets.find(key);
    bool returned = false;
    if (return_to_pool && !state->shutting_down && found != state->buckets.end()) {
        try {
            found->second.idle.push_back(worker);
            returned = true;
        } catch (...) {
            // Failed idle-queue growth falls back to destruction, not a leaked
            // active-worker reservation or a falsely reusable lease.
            worker->kill();
        }
    }
    if (!returned) {
        worker->kill();
        if (found != state->buckets.end() && found->second.total > 0U) --found->second.total;
        ++state->stats.workers_destroyed;
    }
    state->cv.notify_all();
}

}  // namespace

std::string ProcessPoolKey::to_string() const {
    return plugin_id + "|" + plugin_version + "|" + abi_version + "|" +
           manifest_node_id + "|" + cache_identity + "|" + executable_digest +
           "|" + protocol_version + "|" + environment_fingerprint + "|" +
           std::to_string(generation);
}

bool ProcessPoolKey::operator==(const ProcessPoolKey& rhs) const noexcept {
    return plugin_id == rhs.plugin_id &&
           plugin_version == rhs.plugin_version &&
           abi_version == rhs.abi_version &&
           manifest_node_id == rhs.manifest_node_id &&
           cache_identity == rhs.cache_identity &&
           executable_digest == rhs.executable_digest &&
           protocol_version == rhs.protocol_version &&
           environment_fingerprint == rhs.environment_fingerprint &&
           generation == rhs.generation;
}

bool ProcessPoolKey::operator<(const ProcessPoolKey& rhs) const noexcept {
    return to_string() < rhs.to_string();
}

Status validate_process_worker_spec(const ProcessWorkerSpec& spec) {
    if (spec.executable.empty() || contains_nul(spec.executable.string()) ||
        path_has_parent_ref(spec.executable)) {
        return process_error(ErrorCode::kInvalidArgument,
                             "process worker executable path is invalid",
                             "executable",
                             "Use an existing executable path without NUL bytes or parent traversal.");
    }
    std::error_code ec;
    if (!std::filesystem::is_regular_file(spec.executable, ec) || ec) {
        return process_error(ErrorCode::kFileNotFound,
                             "process worker executable does not exist",
                             "executable",
                             "Build or install the worker executable before pooling it.");
    }
    if (spec.pool_root.empty() || contains_nul(spec.pool_root.string()) ||
        path_has_parent_ref(spec.pool_root)) {
        return process_error(ErrorCode::kInvalidArgument,
                             "process pool root is invalid",
                             "pool_root",
                             "Use a writable directory root without NUL bytes or parent traversal.");
    }
    if (!supported_process_protocol(spec.protocol_version)) {
        return process_error(ErrorCode::kPluginVersionMismatch,
                             "unsupported process worker protocol",
                             "protocol_version",
                             "Use openocean.process_worker.v1, openocean.process_worker.v2, openocean.process_worker.v3, or openocean.process_worker.v4.");
    }
    const auto positive_timeout = [](std::chrono::milliseconds value) {
        return value > std::chrono::milliseconds::zero() && value <= kMaxTimeout;
    };
    if (!positive_timeout(spec.init_timeout) ||
        !positive_timeout(spec.run_timeout) ||
        !positive_timeout(spec.control_timeout)) {
        return process_error(ErrorCode::kInvalidArgument,
                             "process worker timeout is outside allowed bounds",
                             "timeout",
                             "Use positive timeouts no larger than 24 hours.");
    }
    if (spec.max_stdout_bytes == 0U || spec.max_stderr_bytes == 0U ||
        spec.max_message_bytes == 0U) {
        return process_error(ErrorCode::kInvalidArgument,
                             "process worker byte limits must be positive",
                             "max_message_bytes",
                             "Set positive stdout, stderr, and message limits.");
    }
    for (const auto& [key, value] : spec.environment) {
        if (key.empty() || contains_nul(key) || contains_nul(value) ||
            key.find('=') != std::string::npos) {
            return process_error(ErrorCode::kInvalidArgument,
                                 "process worker environment entry is invalid",
                                 "environment." + key,
                                 "Use non-empty keys without '=' or embedded NUL bytes.");
        }
    }
    return Status::Ok();
}

Status validate_process_pool_key(const ProcessPoolKey& key) {
    if (key.plugin_id.empty() || key.plugin_version.empty() ||
        key.abi_version.empty() || key.manifest_node_id.empty() ||
        key.cache_identity.empty() || key.executable_digest.empty() ||
        key.protocol_version.empty() || key.environment_fingerprint.empty()) {
        return process_error(ErrorCode::kInvalidArgument,
                             "process pool key contains empty identity fields",
                             "pool_key",
                             "Include plugin, ABI, node, cache, executable, protocol, environment, and generation facts.");
    }
    if (contains_nul(key.to_string())) {
        return process_error(ErrorCode::kInvalidArgument,
                             "process pool key contains a NUL byte",
                             "pool_key",
                             "Remove embedded NUL bytes from pool identity fields.");
    }
    if (!supported_process_protocol(key.protocol_version)) {
        return process_error(ErrorCode::kPluginVersionMismatch,
                             "process pool key protocol is unsupported",
                             "protocol_version",
                             "Use openocean.process_worker.v1, openocean.process_worker.v2, openocean.process_worker.v3, or openocean.process_worker.v4.");
    }
    return Status::Ok();
}

Status validate_process_pool_policy(const ProcessPoolPolicy& policy) {
    if (policy.max_workers == 0U) {
        return process_error(ErrorCode::kInvalidArgument,
                             "process pool max_workers must be positive",
                             "max_workers",
                             "Allow at least one worker per pool key.");
    }
    if (policy.lease_timeout <= std::chrono::milliseconds::zero() ||
        policy.lease_timeout > kMaxTimeout) {
        return process_error(ErrorCode::kInvalidArgument,
                             "process pool lease_timeout is outside allowed bounds",
                             "lease_timeout",
                             "Use a positive lease timeout no larger than 24 hours.");
    }
    if (policy.max_requests_per_worker == 0U) {
        return process_error(ErrorCode::kInvalidArgument,
                             "process pool max_requests_per_worker must be positive",
                             "max_requests_per_worker",
                             "Set a finite positive recycle limit.");
    }
    return Status::Ok();
}

WorkerLease::WorkerLease(std::shared_ptr<void> state,
                         std::shared_ptr<void> worker,
                         ProcessPoolKey key,
                         bool reused) noexcept
    : state_(std::move(state)),
      worker_(std::move(worker)),
      key_(std::move(key)),
      reused_(reused) {}

WorkerLease::~WorkerLease() {
    release();
}

WorkerLease::WorkerLease(WorkerLease&& other) noexcept
    : state_(std::move(other.state_)),
      worker_(std::move(other.worker_)),
      key_(std::move(other.key_)),
      reused_(other.reused_),
      return_to_pool_(other.return_to_pool_) {
    other.return_to_pool_ = false;
}

WorkerLease& WorkerLease::operator=(WorkerLease&& other) noexcept {
    if (this != &other) {
        release();
        state_ = std::move(other.state_);
        worker_ = std::move(other.worker_);
        key_ = std::move(other.key_);
        reused_ = other.reused_;
        return_to_pool_ = other.return_to_pool_;
        other.return_to_pool_ = false;
    }
    return *this;
}

std::string WorkerLease::worker_id() const {
    return worker_ == nullptr ? std::string{} : worker_from(worker_)->worker_id();
}

std::uint64_t WorkerLease::process_id() const noexcept {
    return worker_ == nullptr ? 0U : worker_from(worker_)->process_id();
}

std::size_t WorkerLease::request_count() const noexcept {
    return worker_ == nullptr ? 0U : worker_from(worker_)->request_count();
}

ProcessRunResult WorkerLease::run(const ProcessRunRequest& request) {
    if (worker_ == nullptr) {
        ProcessRunResult result;
        result.request_id = request.request_id;
        result.status = process_error(ErrorCode::kInvalidArgument,
                                      "process worker lease is invalid",
                                      "lease",
                                      "Acquire a new worker lease before running.");
        return result;
    }
    auto result = worker_from(worker_)->run(request, reused_);
    if (!result.ok()) {
        if (result.worker_destroyed && state_ != nullptr) {
            auto state = state_from(state_);
            std::lock_guard<std::mutex> lock(state->mutex);
            if (result.status.code() == ErrorCode::kTimeout) {
                ++state->stats.run_timeouts;
            } else {
                ++state->stats.protocol_failures;
            }
        }
        invalidate();
    }
    return result;
}

void WorkerLease::invalidate() noexcept {
    return_to_pool_ = false;
}

void WorkerLease::release() noexcept {
    if (state_ == nullptr || worker_ == nullptr) return;
    release_worker(state_from(state_), key_, worker_from(worker_), return_to_pool_);
    state_.reset();
    worker_.reset();
}

ProcessWorkerBudget::ProcessWorkerBudget(std::size_t max_workers)
    : state_(std::make_shared<WorkerBudgetState>(max_workers)) {}

void ProcessWorkerPermit::mark_cleanup_failed() noexcept {
    if (state_) std::static_pointer_cast<WorkerBudgetPermit>(state_)->release_allowed = false;
}

Result<ProcessWorkerPermit> ProcessWorkerBudget::acquire(
    const void* owner, std::chrono::steady_clock::time_point deadline,
    const concurrency::CancellationToken& cancellation) {
    auto permit = reserve(owner, deadline, cancellation);
    if (permit.is_error()) return Result<ProcessWorkerPermit>::Error(permit.status());
    return Result<ProcessWorkerPermit>::Ok(ProcessWorkerPermit(std::move(permit).value()));
}

ProcessWorkerBudgetStats ProcessWorkerBudget::stats() const {
    const auto state = std::static_pointer_cast<WorkerBudgetState>(state_);
    std::lock_guard lock(state->mutex);
    return state->stats;
}

void ProcessWorkerBudget::attach_owner(const void* owner, std::function<bool()> reclaim_idle) {
    const auto state = std::static_pointer_cast<WorkerBudgetState>(state_);
    std::lock_guard lock(state->mutex);
    state->reclaimers[owner] = std::move(reclaim_idle);
}

void ProcessWorkerBudget::detach_owner(const void* owner) {
    const auto state = std::static_pointer_cast<WorkerBudgetState>(state_);
    std::lock_guard lock(state->mutex);
    state->reclaimers.erase(owner);
}

Result<std::shared_ptr<void>> ProcessWorkerBudget::reserve(
    const void* owner, std::chrono::steady_clock::time_point deadline,
    const concurrency::CancellationToken& cancellation,
    const concurrency::CancellationToken& owner_shutdown) {
    const auto state = std::static_pointer_cast<WorkerBudgetState>(state_);
    std::unique_lock lock(state->mutex);
    if (state->stats.max_workers == 0) return Result<std::shared_ptr<void>>::Error(process_error(
        ErrorCode::kInvalidArgument, "worker budget must be positive", "worker_budget",
        "Configure a positive engine-wide worker limit."));
    const auto ticket = state->next_ticket++;
    state->waiters.push_back({ticket, owner});
    while (true) {
        const bool cancelled = cancellation.is_cancelled() || owner_shutdown.is_cancelled();
        if (cancelled || std::chrono::steady_clock::now() >= deadline) {
            std::erase_if(state->waiters, [ticket](const auto& waiter) { return waiter.ticket == ticket; });
            state->cv.notify_all();
            return Result<std::shared_ptr<void>>::Error(process_error(
                cancelled ? ErrorCode::kCancelled : ErrorCode::kTimeout,
                cancelled ? "worker budget wait cancelled" : "worker budget wait timed out",
                "worker_budget", "Release idle workers or wait for an active run to complete."));
        }
        auto next = std::find_if(state->waiters.begin(), state->waiters.end(),
            [&](const auto& waiter) { return waiter.owner != state->last_owner; });
        if (next == state->waiters.end()) next = state->waiters.begin();
        if (next->ticket == ticket && state->stats.active_workers < state->stats.max_workers) {
            // Allocate before accounting so allocation failure cannot leak a slot.
            auto permit = std::make_shared<WorkerBudgetPermit>(state);
            ++state->stats.active_workers;
            state->stats.peak_workers = std::max(state->stats.peak_workers, state->stats.active_workers);
            state->last_owner = owner;
            state->waiters.erase(next);
            state->cv.notify_all();
            return Result<std::shared_ptr<void>>::Ok(std::move(permit));
        }
        // Ask owners to retire unused workers without holding the budget lock.
        // Owners alone mutate their pool and resources; active leases are never reclaimed.
        std::vector<std::function<bool()>> reclaimers;
        if (state->stats.active_workers >= state->stats.max_workers) {
            for (const auto& [_, reclaim] : state->reclaimers) reclaimers.push_back(reclaim);
        }
        lock.unlock();
        const bool reclaimed = std::any_of(reclaimers.begin(), reclaimers.end(),
            [](const auto& reclaim) { return reclaim(); });
        lock.lock();
        if (!reclaimed) (void)state->cv.wait_for(lock, std::chrono::milliseconds(20));
    }
}

ProcessPoolManager::ProcessPoolManager(ProcessPoolPolicy policy,
    std::shared_ptr<ProcessWorkerBudget> budget, const void* budget_owner)
    : state_(std::make_shared<PoolState>(policy, budget ? std::move(budget)
                : std::make_shared<ProcessWorkerBudget>(policy.max_workers))) {
    const auto state = state_from(state_);
    state->budget_owner = budget_owner ? budget_owner : state.get();
    const std::weak_ptr<PoolState> weak_state = state;
    state->budget->attach_owner(state.get(), [weak_state] {
        const auto owner = weak_state.lock();
        if (!owner) return false;
        std::shared_ptr<PersistentProcessWorker> idle;
        {
            std::lock_guard lock(owner->mutex);
            for (auto& [_, bucket] : owner->buckets) {
                if (bucket.idle.empty()) continue;
                idle = std::move(bucket.idle.front());
                bucket.idle.pop_front();
                --bucket.total;
                ++owner->stats.workers_destroyed;
                break;
            }
        }
        if (!idle) return false;
        idle->kill();
        owner->cv.notify_all();
        return true;
    });
}

ProcessPoolManager::~ProcessPoolManager() {
    shutdown();
    const auto state = state_from(state_);
    state->budget->detach_owner(state.get());
}

Result<WorkerLease> ProcessPoolManager::acquire(const ProcessPoolKey& key,
                                                const ProcessWorkerSpec& spec,
                                                const concurrency::CancellationToken& cancellation) {
    auto key_status = validate_process_pool_key(key);
    if (!key_status.ok()) return Result<WorkerLease>::Error(std::move(key_status));
    auto spec_status = validate_process_worker_spec(spec);
    if (!spec_status.ok()) return Result<WorkerLease>::Error(std::move(spec_status));
    auto state = state_from(state_);
    auto policy_status = validate_process_pool_policy(state->policy);
    if (!policy_status.ok()) return Result<WorkerLease>::Error(std::move(policy_status));

    const auto deadline = std::chrono::steady_clock::now() + state->policy.lease_timeout;
    const auto key_text = key.to_string();
    bool reserved_new_worker = false;
    std::uint64_t worker_number = 0;

    {
        std::unique_lock<std::mutex> lock(state->mutex);
        while (true) {
            if (state->shutting_down || cancellation.is_cancelled()) {
                return Result<WorkerLease>::Error(process_error(
                    ErrorCode::kCancelled,
                    "process pool is shutting down",
                    "pool",
                    "Create a new ProcessPoolManager for new work."));
            }
            auto& bucket = state->buckets[key];
            cleanup_expired_idle_locked(*state, bucket);
            if (!bucket.idle.empty()) {
                auto worker = bucket.idle.front();
                bucket.idle.pop_front();
                ++state->stats.workers_reused;
                ++state->stats.leases_acquired;
                ++state->stats.active_leases;
                state->stats.peak_active_leases =
                    std::max(state->stats.peak_active_leases,
                             state->stats.active_leases);
                return Result<WorkerLease>::Ok(
                    WorkerLease(state_, std::move(worker), key, true));
            }
            if (bucket.total < state->policy.max_workers) {
                const auto budget_stats = state->budget->stats();
                if (budget_stats.active_workers >= budget_stats.max_workers) {
                    // Reclaim our own idle worker for another key; never steal an
                    // active lease or clean another run's store.
                    for (auto& [other_key, other_bucket] : state->buckets) {
                        if (other_key != key && !other_bucket.idle.empty()) {
                            auto idle = std::move(other_bucket.idle.front());
                            other_bucket.idle.pop_front();
                            idle->kill();
                            --other_bucket.total;
                            ++state->stats.workers_destroyed;
                            break;
                        }
                    }
                }
                ++bucket.total;
                worker_number = state->next_worker_id++;
                reserved_new_worker = true;
                break;
            }
            (void)state->cv.wait_for(lock, std::chrono::milliseconds(20));
            if (std::chrono::steady_clock::now() >= deadline) {
                ++state->stats.leases_timed_out;
                return Result<WorkerLease>::Error(process_error(
                    ErrorCode::kTimeout,
                    "process pool lease timed out waiting for an idle worker",
                    "lease_timeout",
                    "Increase max_workers, reduce worker runtime, or increase lease_timeout."));
            }
        }
    }

    auto permit = state->budget->reserve(state->budget_owner, deadline, cancellation, state->shutdown_source.token());
    if (permit.is_error()) {
        std::lock_guard lock(state->mutex);
        auto& bucket = state->buckets[key];
        if (reserved_new_worker && bucket.total > 0U) --bucket.total;
        state->cv.notify_all();
        return Result<WorkerLease>::Error(permit.status());
    }
    {
        std::lock_guard lock(state->mutex);
        if (state->shutting_down || cancellation.is_cancelled()) {
            auto& bucket = state->buckets[key];
            if (reserved_new_worker && bucket.total > 0U) --bucket.total;
            state->cv.notify_all();
            return Result<WorkerLease>::Error(process_error(ErrorCode::kCancelled,
                "worker launch cancelled", "pool", "Create a new run for new work."));
        }
    }
    const auto worker_id = "worker-" + std::to_string(worker_number);
    const auto worker_dir = spec.pool_root / safe_token(key_text) / worker_id;
    auto worker = std::make_shared<PersistentProcessWorker>(spec,
                                                            key,
                                                            worker_id,
                                                            worker_dir, std::move(permit).value(),
                                                            state->shutdown_source.token());
    auto started = worker->start(cancellation);
    if (!started.ok()) {
        std::lock_guard<std::mutex> lock(state->mutex);
        auto& bucket = state->buckets[key];
        if (reserved_new_worker && bucket.total > 0U) --bucket.total;
        ++state->stats.workers_destroyed;
        state->cv.notify_all();
        return Result<WorkerLease>::Error(std::move(started));
    }
    {
        std::lock_guard<std::mutex> lock(state->mutex);
        if (state->shutting_down || cancellation.is_cancelled()) {
            worker->kill();
            auto& bucket = state->buckets[key];
            if (bucket.total > 0U) --bucket.total;
            ++state->stats.workers_destroyed;
            state->cv.notify_all();
            return Result<WorkerLease>::Error(process_error(ErrorCode::kCancelled,
                "worker launch cancelled", "pool", "Create a new run for new work."));
        }
        ++state->stats.workers_started;
        ++state->stats.leases_acquired;
        ++state->stats.active_leases;
        state->stats.peak_active_leases =
            std::max(state->stats.peak_active_leases,
                     state->stats.active_leases);
    }
    return Result<WorkerLease>::Ok(WorkerLease(state_, std::move(worker), key, false));
}

const void* ProcessPoolManager::budget_owner() const noexcept {
    return state_from(state_)->budget_owner;
}

std::shared_ptr<ProcessWorkerBudget> ProcessPoolManager::worker_budget() const {
    return state_from(state_)->budget;
}

ProcessPoolStats ProcessPoolManager::stats() const {
    auto state = state_from(state_);
    std::lock_guard<std::mutex> lock(state->mutex);
    auto stats = state->stats;
    for (const auto& [_, bucket] : state->buckets) {
        stats.idle_workers += bucket.idle.size();
        stats.active_workers += bucket.total >= bucket.idle.size()
                                    ? bucket.total - bucket.idle.size()
                                    : 0U;
    }
    return stats;
}

void ProcessPoolManager::shutdown() {
    auto state = state_from(state_);
    std::deque<std::shared_ptr<PersistentProcessWorker>> workers;
    {
        std::lock_guard<std::mutex> lock(state->mutex);
        if (state->shutting_down) return;
        state->shutting_down = true;
        state->shutdown_source.cancel();
        for (auto& [_, bucket] : state->buckets) {
            while (!bucket.idle.empty()) {
                workers.push_back(std::move(bucket.idle.front()));
                bucket.idle.pop_front();
                if (bucket.total > 0U) --bucket.total;
            }
        }
    }
    for (auto& worker : workers) {
        if (worker) worker->shutdown();
    }
    {
        std::lock_guard<std::mutex> lock(state->mutex);
        state->stats.workers_destroyed += workers.size();
        state->cv.notify_all();
    }
}

std::map<std::string, std::string> process_pool_snapshot_attributes(
    const ProcessPoolKey& key,
    const ProcessRunResult& result) {
    return {
        {"process.pool.enabled", "true"},
        {"process.pool.key", key.to_string()},
        {"process.pool.generation", std::to_string(key.generation)},
        {"process.worker.id", result.worker_id},
        {"process.worker.pid", std::to_string(result.process_id)},
        {"process.worker.reused", result.reused_worker ? "true" : "false"},
        {"process.worker.request_index", std::to_string(result.request_index)},
        {"process.worker.destroyed", result.worker_destroyed ? "true" : "false"},
    };
}

}  // namespace openocean::process
