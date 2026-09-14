#include <algorithm>
#include <array>
#include <condition_variable>
#include <deque>
#include <fstream>
#include <iomanip>
#include <iterator>
#include <limits>
#include <mutex>
#include <nlohmann/json.hpp>
#include <numeric>
#include <set>
#include <sstream>
#include <thread>
#include <utility>

#include "openocean/io/json.hpp"
#include "openocean/process/process_lifecycle.hpp"
#include "openocean/process/process_pool.hpp"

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
#include "bounded_worker_io.hpp"
#include "persistent_worker.hpp"
#include "pool_validation.hpp"
#include "windows_arguments.hpp"
#include "worker_budget_state.hpp"
namespace openocean::process::detail {
using Json = nlohmann::json;
#ifdef _WIN32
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
struct PersistentProcessWorker::Impl {
public:
    Impl(ProcessWorkerSpec spec, ProcessPoolKey key, std::string worker_id,
         std::filesystem::path worker_dir, std::shared_ptr<void> budget_permit,
         concurrency::CancellationToken owner_shutdown)
        : spec_(std::move(spec)),
          key_(std::move(key)),
          worker_id_(std::move(worker_id)),
          worker_dir_(std::move(worker_dir)),
          budget_permit_(std::move(budget_permit)),
          owner_shutdown_(std::move(owner_shutdown)) {}

    ~Impl() { shutdown(); }

    Impl(const Impl&) = delete;
    Impl& operator=(const Impl&) = delete;

    [[nodiscard]] Status start(const concurrency::CancellationToken& cancellation = {}) {
        std::error_code ec;
        std::filesystem::create_directories(worker_dir_, ec);
        if (ec || !path_inside_root(worker_dir_, spec_.pool_root)) {
            return process_error(ErrorCode::kIoError,
                                 "process worker directory cannot be created safely", "pool_root",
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
            return process_error(ErrorCode::kIoError, "failed to create process worker pipes",
                                 "stdio", "Check operating system pipe resources.");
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

        process::detail::InheritedHandles inherited(
            {stdin_read.get(), stdout_write.get(), stderr_write.get()});
        if (!inherited.valid())
            return process_error(ErrorCode::kIoError,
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
        const BOOL created =
            CreateProcessA(executable.c_str(), command_buffer.data(), nullptr, nullptr, TRUE,
                           CREATE_NO_WINDOW | CREATE_SUSPENDED | EXTENDED_STARTUPINFO_PRESENT,
                           environment_block.data(), working_directory.c_str(),
                           &startup_info.StartupInfo, &process_info);
        stdin_read.reset();
        stdout_write.reset();
        stderr_write.reset();
        if (!created) {
            return process_error(ErrorCode::kIoError, "failed to launch process worker",
                                 "executable",
                                 "Check executable path, arguments, and permissions.");
        }
        process_handle_ = UniqueHandle(process_info.hProcess);
        thread_handle_ = UniqueHandle(process_info.hThread);
        process_id_ = static_cast<std::uint64_t>(process_info.dwProcessId);

        if (!process_job_.bind_and_resume(process_handle_.get(), thread_handle_.get())) {
            return process_error(ErrorCode::kIoError, "failed to isolate process worker tree",
                                 "process_tree",
                                 "Check Job Object permissions and nesting restrictions.");
        }

        alive_ = true;  // The process is owned before creating any host threads.
        try {
            stdout_thread_ =
                std::thread(read_windows_stream, stdout_read_.get(), spec_.max_message_bytes, true,
                            std::ref(stdout_lines_), std::ref(stdout_unused_text_),
                            std::ref(stdout_truncated_), std::ref(stdout_closed_),
                            std::ref(io_mutex_), std::ref(line_cv_), std::cref(stop_readers_));
            stderr_thread_ = std::thread(
                read_windows_stream, stderr_read_.get(), spec_.max_stderr_bytes, false,
                std::ref(stderr_unused_lines_), std::ref(stderr_text_), std::ref(stderr_truncated_),
                std::ref(stderr_closed_), std::ref(stderr_mutex_), std::ref(stderr_cv_),
                std::cref(stop_readers_));
        } catch (...) {
            kill();
            return process_error(ErrorCode::kResourceExhausted,
                                 "failed to create process reader threads", "stdio.threads",
                                 "Release host thread resources before starting another worker.");
        }
#else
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
            return process_error(ErrorCode::kIoError, "failed to create process worker pipes",
                                 "stdio", "Check operating system pipe resources.");
        }
        const pid_t pid = ::fork();
        if (pid < 0) {
            ::close(stdin_pipe[0]);
            ::close(stdin_pipe[1]);
            ::close(stdout_pipe[0]);
            ::close(stdout_pipe[1]);
            ::close(stderr_pipe[0]);
            ::close(stderr_pipe[1]);
            return process_error(ErrorCode::kIoError, "failed to launch process worker",
                                 "executable", "Check executable path and permissions.");
        }
        if (pid == 0) {
            if (!process::detail::isolate_child()) _exit(126);
            if (::dup2(stdin_pipe[0], STDIN_FILENO) < 0 ||
                ::dup2(stdout_pipe[1], STDOUT_FILENO) < 0 ||
                ::dup2(stderr_pipe[1], STDERR_FILENO) < 0)
                _exit(126);
            ::close(stdin_pipe[0]);
            ::close(stdin_pipe[1]);
            ::close(stdout_pipe[0]);
            ::close(stdout_pipe[1]);
            ::close(stderr_pipe[0]);
            ::close(stderr_pipe[1]);
            if (::chdir(worker_dir_.c_str()) != 0) _exit(126);

            ::execve(spec_.executable.c_str(), argv.data(), envp.data());
            _exit(127);
        }
        if (!process::detail::bind_child(pid)) (void)::kill(pid, SIGKILL);
        process_id_ = static_cast<std::uint64_t>(pid);
        stdin_fd_ = stdin_pipe[1];
        ::close(stdin_pipe[0]);
        ::close(stdout_pipe[1]);
        ::close(stderr_pipe[1]);
        alive_ = true;  // The process is owned before creating any host threads.
        try {
            stdout_thread_ =
                std::thread(read_posix_stream, stdout_pipe[0], spec_.max_message_bytes, true,
                            std::ref(stdout_lines_), std::ref(stdout_unused_text_),
                            std::ref(stdout_truncated_), std::ref(stdout_closed_),
                            std::ref(io_mutex_), std::ref(line_cv_), std::cref(stop_readers_));
            stderr_thread_ = std::thread(read_posix_stream, stderr_pipe[0], spec_.max_stderr_bytes,
                                         false, std::ref(stderr_unused_lines_),
                                         std::ref(stderr_text_), std::ref(stderr_truncated_),
                                         std::ref(stderr_closed_), std::ref(stderr_mutex_),
                                         std::ref(stderr_cv_), std::cref(stop_readers_));
        } catch (...) {
            if (!stdout_thread_.joinable()) ::close(stdout_pipe[0]);
            if (!stderr_thread_.joinable()) ::close(stderr_pipe[0]);
            kill();
            return process_error(ErrorCode::kResourceExhausted,
                                 "failed to create process reader threads", "stdio.threads",
                                 "Release host thread resources before starting another worker.");
        }
#endif
        auto init = transact("init", worker_id_ + ":init", worker_id_, worker_id_, Json::object(),
                             spec_.init_timeout, cancellation);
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
            result.status =
                process_error(ErrorCode::kCancelled, "worker request cancelled", "cancellation",
                              "Start a new run to execute this worker.");
            return result;
        }
        if (!alive_) {
            result.status = process_error(ErrorCode::kRuntimeError, "process worker is not alive",
                                          "worker", "Acquire a fresh worker lease.");
            result.worker_destroyed = true;
            return result;
        }
        if (request.request_id.empty() || contains_nul(request.request_id)) {
            result.status =
                process_error(ErrorCode::kInvalidArgument, "process worker request_id is invalid",
                              "request_id", "Use a non-empty request id without NUL bytes.");
            return result;
        }
        if (request.payload && !request.payload_json.empty()) {
            result.status = Status::Error(ErrorCode::kInvalidArgument,
                                          "payload and payload_json are mutually exclusive");
            return result;
        }
        Json payload = Json::object();
        if (request.payload) {
            auto status =
                io::validate_json(*request.payload, {.max_bytes = spec_.max_message_bytes});
            if (!status.ok()) {
                result.status = status;
                return result;
            }
            payload = *request.payload;
        } else if (!request.payload_json.empty()) {
            auto decoded =
                io::parse_json(request.payload_json, {.max_bytes = spec_.max_message_bytes});
            if (!decoded.ok()) {
                result.status = decoded.status();
                return result;
            }
            payload = std::move(decoded).value();
        }
        const auto timeout = request.timeout > std::chrono::milliseconds::zero()
                                 ? request.timeout
                                 : spec_.run_timeout;
        const bool simulation_command =
            request.command == "sim_init" || request.command == "sim_activate" ||
            request.command == "sim_checkpoint" || request.command == "sim_restore" ||
            request.command == "sim_finalize";
        if (request.command != "run" &&
            (spec_.protocol_version != kProcessWorkerProtocolV4 || !simulation_command)) {
            result.status =
                process_error(ErrorCode::kPluginVersionMismatch,
                              "process worker command is unsupported by this protocol", "command",
                              "Use run for v1-v3 or a sim_* command with process_worker.v4.");
            return result;
        }
        if (request.run_id.empty() || contains_nul(request.run_id)) {
            result.status =
                process_error(ErrorCode::kInvalidArgument, "process worker run_id is invalid",
                              "run_id", "Use a non-empty stable run id without NUL bytes.");
            return result;
        }
        if (request.node_id.empty() || contains_nul(request.node_id)) {
            result.status =
                process_error(ErrorCode::kInvalidArgument, "process worker node_id is invalid",
                              "node_id", "Use a non-empty node id without NUL bytes.");
            return result;
        }
        auto response = transact(request.command, request.request_id, request.run_id,
                                 request.node_id, payload, timeout, request.cancellation);
        result.stderr_text = stderr_snapshot();
        result.request_index = request_count_;
        if (!response.ok()) {
            result.status = response.status;
            result.worker_destroyed = true;
            return result;
        }
        if (stderr_truncated()) {
            result.status = process_error(
                ErrorCode::kResourceExhausted, "process worker stderr exceeds max_stderr_bytes",
                "max_stderr_bytes", "Reduce worker diagnostics or raise the audited stderr limit.");
            kill();
            result.worker_destroyed = true;
            return result;
        }
        ++request_count_;
        result.request_index = request_count_;
        result.payload = response.payload;
        if (!request.payload) result.payload_json = response.payload.dump();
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
            cleaned =
                process::detail::reap_child(static_cast<pid_t>(process_id_), status) && cleaned;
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
                std::static_pointer_cast<WorkerBudgetPermit>(budget_permit_)->release_allowed &&
                cleaned;
            budget_permit_.reset();
        }
        std::error_code ec;
        std::filesystem::remove_all(worker_dir_, ec);
    }

private:
    struct TransactionResult {
        Status status = Status::Ok();
        Json payload = Json::object();
        [[nodiscard]] bool ok() const noexcept { return status.ok(); }
    };

    [[nodiscard]] Status send_control_response(const std::string& kind,
                                               const std::string& request_id, bool ok,
                                               const Json& payload, std::string message = {}) {
        Json response;
        response["protocol"] = spec_.protocol_version;
        response["kind"] = kind;
        response["request_id"] = request_id;
        response["ok"] = ok;
        response["payload"] = payload;
        if (!message.empty()) response["message"] = std::move(message);
        return write_line(response.dump() + "\n");
    }

    [[nodiscard]] Status handle_alloc_request(const Json& response, const std::string& request_id) {
        if (spec_.protocol_version != kProcessWorkerProtocolV2 &&
            spec_.protocol_version != kProcessWorkerProtocolV3 &&
            spec_.protocol_version != kProcessWorkerProtocolV4) {
            return process_error(
                ErrorCode::kPluginVersionMismatch,
                "process worker allocation messages require a shared-artifact protocol", "protocol",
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
            return process_error(
                ErrorCode::kPluginVersionMismatch,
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
        request.producer_plugin_version =
            payload.value("producer_plugin_version", key_.plugin_version);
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
            (void)send_control_response("alloc_response", request_id, false, Json::object(),
                                        status.message());
            return status;
        }
        pending_artifact_leases_.insert(allocated.value().lease_id);

        Json descriptor =
            artifact::artifact_descriptor_to_json_object(allocated.value().descriptor);
        Json payload_out{
            {"lease_id", allocated.value().lease_id},
            {"shared_name", allocated.value().shared_name},
            {"shared_layout", artifact::kSharedArtifactLayoutVersion},
            {"bytes", allocated.value().bytes},
            {"descriptor", descriptor},
        };
        return send_control_response("alloc_response", request_id, true, payload_out);
    }

    [[nodiscard]] Status handle_artifact_commit(const Json& response,
                                                const std::string& request_id) {
        if (spec_.protocol_version != kProcessWorkerProtocolV2 &&
            spec_.protocol_version != kProcessWorkerProtocolV3 &&
            spec_.protocol_version != kProcessWorkerProtocolV4) {
            return process_error(
                ErrorCode::kPluginVersionMismatch,
                "process worker commit messages require a shared-artifact protocol", "protocol",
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
            (void)send_control_response("artifact_commit_response", request_id, false,
                                        Json::object(), status.message());
            return status;
        }
        pending_artifact_leases_.erase(commit.lease_id);
        auto descriptor = spec_.shared_artifacts->descriptor_for_lease(commit.lease_id);
        Json payload_out;
        if (descriptor.ok()) {
            payload_out["descriptor"] =
                artifact::artifact_descriptor_to_json_object(descriptor.value());
        }
        return send_control_response("artifact_commit_response", request_id, true, payload_out);
    }

    [[nodiscard]] TransactionResult transact(
        std::string kind, const std::string& request_id, std::string run_id, std::string node_id,
        const Json& payload, std::chrono::milliseconds timeout,
        const concurrency::CancellationToken& cancellation = {}) try {
        struct PendingCleanup {
            Impl* worker;
            ~PendingCleanup() { worker->release_pending_artifacts(); }
        } pending_cleanup{this};
        TransactionResult result;
        if (timeout <= std::chrono::milliseconds::zero() || timeout > kMaxTimeout) {
            result.status = process_error(
                ErrorCode::kInvalidArgument, "process worker timeout is outside allowed bounds",
                "timeout", "Use a positive timeout no larger than 24 hours.");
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
                result.status =
                    process_error(ErrorCode::kCancelled, "process worker request cancelled",
                                  "cancellation", "The owned process tree will be stopped.");
                kill();
                return result;
            }
            const auto remaining = std::chrono::duration_cast<std::chrono::milliseconds>(
                deadline - std::chrono::steady_clock::now());
            if (remaining <= std::chrono::milliseconds::zero()) {
                result.status =
                    process_error(ErrorCode::kTimeout, "process worker request timed out",
                                  "timeout", "Kill the worker and retry with a fresh process.");
                kill();
                return result;
            }
            auto line = read_line(remaining, cancellation);
            if (line.is_error()) {
                result.status = line.status();
                kill();
                return result;
            }
            auto decoded = io::parse_json(line.value(), {.max_bytes = spec_.max_message_bytes});
            if (!decoded.ok() || !decoded.value().is_object()) {
                result.status = process_error(ErrorCode::kJsonSyntax,
                                              "process worker response is not valid JSON", "stdout",
                                              "Emit one NDJSON object per request.");
                kill();
                return result;
            }
            Json response = std::move(decoded).value();
            if (response.value("protocol", "") != spec_.protocol_version) {
                result.status = process_error(ErrorCode::kPluginVersionMismatch,
                                              "process worker protocol mismatch", "protocol",
                                              "Use protocol " + spec_.protocol_version + ".");
                kill();
                return result;
            }
            if (response.value("request_id", "") != request_id) {
                result.status = process_error(ErrorCode::kInvalidArgument,
                                              "process worker response request_id mismatch",
                                              "request_id", "Echo the request_id exactly.");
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
                result.status =
                    process_error(ErrorCode::kMissingDependency,
                                  "process worker returned before committing allocated artifacts",
                                  "artifact_commit",
                                  "Commit every framework allocation before returning run_result.");
                kill();
                return result;
            }

            if (!response.value("ok", false)) {
                result.status =
                    process_error(ErrorCode::kPluginError,
                                  response.value("message", "process worker returned ok=false"),
                                  "response.ok", "Inspect worker diagnostics and stderr.");
                kill();
                return result;
            }
            result.payload = response.contains("payload") ? response["payload"] : Json::object();
            return result;
        }
    } catch (const Json::exception&) {
        kill();
        TransactionResult result;
        result.status = process_error(
            ErrorCode::kTypeMismatch,
            "process worker response contains a field with an invalid type", "response",
            "Emit the declared protocol field types; the worker was destroyed.");
        return result;
    }

    [[nodiscard]] Status write_line(const std::string& line,
                                    std::chrono::steady_clock::time_point deadline =
                                        std::chrono::steady_clock::time_point::max(),
                                    const concurrency::CancellationToken& cancellation = {}) {
        if (line.size() > spec_.max_message_bytes) {
            return process_error(
                ErrorCode::kResourceExhausted, "process worker request exceeds max_message_bytes",
                "max_message_bytes", "Reduce payload size or use artifact references.");
        }
#ifdef _WIN32
        const auto write_deadline =
            std::min(deadline, std::chrono::steady_clock::now() + spec_.control_timeout);
        std::atomic<bool> done{false};
        bool ok = false;
        std::thread writer([&] {
            DWORD written = 0;
            ok = WriteFile(stdin_write_.get(), line.data(), static_cast<DWORD>(line.size()),
                           &written, nullptr) &&
                 written == line.size();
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
                std::static_pointer_cast<WorkerBudgetPermit>(budget_permit_)->release_allowed =
                    false;
        }
        if (interrupted) (void)CancelSynchronousIo(static_cast<HANDLE>(writer.native_handle()));
        writer.join();
        if (interrupted || !ok)
            return process_error((cancellation.is_cancelled() || owner_shutdown_.is_cancelled())
                                     ? ErrorCode::kCancelled
                                     : (interrupted ? ErrorCode::kTimeout : ErrorCode::kIoError),
                                 "failed or timed out writing process worker stdin", "stdin",
                                 "Restart the worker and retry.");

#else
        if (!process::detail::write_pipe(
                stdin_fd_, line,
                std::min(deadline, std::chrono::steady_clock::now() + spec_.control_timeout),
                cancellation, owner_shutdown_)) {
            return process_error((cancellation.is_cancelled() || owner_shutdown_.is_cancelled())
                                     ? ErrorCode::kCancelled
                                     : ErrorCode::kIoError,
                                 "failed or timed out writing process worker stdin", "stdin",
                                 "Restart the worker and retry.");
        }
#endif
        return Status::Ok();
    }

    [[nodiscard]] Result<std::string> read_line(
        std::chrono::milliseconds timeout, const concurrency::CancellationToken& cancellation) {
        const auto deadline = std::chrono::steady_clock::now() + timeout;
        std::unique_lock<std::mutex> lock(io_mutex_);
        while (stdout_lines_.empty() && !stdout_truncated_ && !stdout_closed_) {
            if ((cancellation.is_cancelled() || owner_shutdown_.is_cancelled()))
                return Result<std::string>::Error(
                    process_error(ErrorCode::kCancelled, "process worker request cancelled",
                                  "cancellation", "The owned process tree will be stopped."));
            (void)line_cv_.wait_for(lock, std::chrono::milliseconds(20));
            if (std::chrono::steady_clock::now() >= deadline) {
                return Result<std::string>::Error(
                    process_error(ErrorCode::kTimeout, "process worker request timed out",
                                  "timeout", "Kill the worker and retry with a fresh process."));
            }
        }
        if (stdout_truncated_) {
            return Result<std::string>::Error(process_error(
                ErrorCode::kResourceExhausted, "process worker stdout exceeds max_message_bytes",
                "max_message_bytes", "Emit one compact NDJSON response or use artifacts."));
        }
        if (stdout_lines_.empty() && stdout_closed_) {
            return Result<std::string>::Error(process_error(
                ErrorCode::kRuntimeError, "process worker closed stdout before responding",
                "stdout", "Inspect worker crash diagnostics and acquire a fresh worker."));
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

PersistentProcessWorker::PersistentProcessWorker(ProcessWorkerSpec spec, ProcessPoolKey key,
                                                 std::string worker_id,
                                                 std::filesystem::path worker_dir,
                                                 std::shared_ptr<void> budget_permit,
                                                 concurrency::CancellationToken owner_shutdown)
    : impl_(std::make_unique<Impl>(std::move(spec), std::move(key), std::move(worker_id),
                                   std::move(worker_dir), std::move(budget_permit),
                                   std::move(owner_shutdown))) {}
PersistentProcessWorker::~PersistentProcessWorker() = default;
Status PersistentProcessWorker::start(const concurrency::CancellationToken& token) {
    return impl_->start(token);
}
bool PersistentProcessWorker::alive() const noexcept { return impl_->alive(); }
const std::string& PersistentProcessWorker::worker_id() const noexcept {
    return impl_->worker_id();
}
std::uint64_t PersistentProcessWorker::process_id() const noexcept { return impl_->process_id(); }
std::size_t PersistentProcessWorker::request_count() const noexcept {
    return impl_->request_count();
}
std::filesystem::file_time_type PersistentProcessWorker::last_used() const noexcept {
    return impl_->last_used();
}
ProcessRunResult PersistentProcessWorker::run(const ProcessRunRequest& request, bool reused) {
    return impl_->run(request, reused);
}
bool PersistentProcessWorker::reset(std::chrono::milliseconds timeout) {
    return impl_->reset(timeout);
}
bool PersistentProcessWorker::health(std::chrono::milliseconds timeout) {
    return impl_->health(timeout);
}
void PersistentProcessWorker::shutdown() noexcept { impl_->shutdown(); }
void PersistentProcessWorker::kill() noexcept { impl_->kill(); }
}  // namespace openocean::process::detail
