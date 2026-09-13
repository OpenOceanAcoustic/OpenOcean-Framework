#include "python_environment.hpp"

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

#include "openocean/cache/fingerprint.hpp"
#include "openocean/python/python_worker.hpp"
#include "python_codec.hpp"
#include "python_support.hpp"
namespace openocean::python {
namespace detail {
constexpr std::chrono::milliseconds kMaxTimeout{24LL * 60LL * 60LL * 1000LL};
[[nodiscard]] PythonEnvironmentSpec effective_environment_spec(const PythonWorkerSpec& spec) {
    auto environment = spec.environment_spec;
    if (environment.environment_id.empty()) environment.environment_id = "default";
    if (!spec.python_executable.empty()) {
        environment.python_executable = spec.python_executable;
    }
    for (const auto& [key, value] : spec.environment) {
        environment.environment[key] = value;
    }
    return environment;
}

[[nodiscard]] char path_list_separator() noexcept {
#ifdef _WIN32
    return ';';
#else
    return ':';
#endif
}

void hash_text(std::uint64_t& hash, std::string_view text) noexcept {
    constexpr std::uint64_t kPrime = 1099511628211ULL;
    for (const char ch : text) {
        hash ^= static_cast<unsigned char>(ch);
        hash *= kPrime;
    }
    hash ^= 0xFFU;
    hash *= kPrime;
}

[[nodiscard]] std::string hex64(std::uint64_t value) {
    constexpr std::string_view digits = "0123456789abcdef";
    std::string out(16U, '0');
    for (std::size_t index = 0; index < out.size(); ++index) {
        const auto shift = static_cast<unsigned>((out.size() - index - 1U) * 4U);
        out[index] = digits[(value >> shift) & 0x0FULL];
    }
    return out;
}

[[nodiscard]] std::filesystem::path canonical_existing_path(const std::filesystem::path& path) {
    std::error_code ec;
    auto canonical = std::filesystem::canonical(path, ec);
    if (ec) return normalized_absolute(path);
    return canonical.lexically_normal();
}

[[nodiscard]] std::string join_path_entries(const std::vector<std::filesystem::path>& paths) {
    std::string joined;
    for (const auto& path : paths) {
        if (!joined.empty()) joined.push_back(path_list_separator());
        joined += canonical_existing_path(path).string();
    }
    return joined;
}

void prepend_environment_path(std::unordered_map<std::string, std::string>& environment,
                              std::string key, const std::vector<std::filesystem::path>& paths) {
    if (paths.empty()) return;
    auto prefix = join_path_entries(paths);
    if (prefix.empty()) return;
    const auto it = environment.find(key);
    if (it != environment.end() && !it->second.empty()) {
        prefix.push_back(path_list_separator());
        prefix += it->second;
    }
    environment[std::move(key)] = std::move(prefix);
}

[[nodiscard]] std::string environment_fingerprint(const PythonResolvedEnvironment& environment) {
    constexpr std::uint64_t kOffset = 14695981039346656037ULL;
    std::uint64_t hash = kOffset;

    hash_text(hash, "python-env-v1");
    hash_text(hash, environment.environment_id);
    hash_text(hash, canonical_existing_path(environment.python_executable).string());

    std::vector<std::pair<std::string, std::string>> entries;
    entries.reserve(environment.environment.size());
    for (const auto& entry : environment.environment) entries.emplace_back(entry);
    std::sort(entries.begin(), entries.end());
    for (const auto& [key, value] : entries) {
        hash_text(hash, key);
        hash_text(hash, value);
    }

    return "python-env-v1:" + hex64(hash);
}

[[nodiscard]] std::string join_u64_vector(const std::vector<std::uint64_t>& values) {
    std::string out;
    for (const auto value : values) {
        if (!out.empty()) out.push_back(',');
        out += std::to_string(value);
    }
    return out;
}

[[nodiscard]] Status validate_environment_map(
    const std::unordered_map<std::string, std::string>& environment, std::string_view field_path) {
    for (const auto& [key, value] : environment) {
        if (key.empty() || contains_nul(key) || contains_nul(value) ||
            key.find('=') != std::string::npos) {
            return python_error(
                ErrorCode::kInvalidArgument, "Python worker environment entry is invalid",
                owned(field_path) + "." + key,
                "Use non-empty environment keys without '=' or embedded NUL bytes.");
        }
    }
    return Status::Ok();
}

[[nodiscard]] Status validate_environment_path_entries(
    const std::vector<std::filesystem::path>& entries, std::string_view field_path) {
    std::error_code ec;
    for (std::size_t index = 0; index < entries.size(); ++index) {
        const auto& path = entries[index];
        const auto indexed = owned(field_path) + "." + std::to_string(index);
        if (path.empty() || path_has_nul(path)) {
            return python_error(ErrorCode::kInvalidArgument,
                                "Python environment path entry is invalid", indexed,
                                "Use non-empty path entries without embedded NUL bytes.");
        }
        if (!std::filesystem::exists(path, ec) || !std::filesystem::is_directory(path, ec)) {
            return python_error(ErrorCode::kFileNotFound,
                                "Python environment path entry does not exist", indexed,
                                "Provide an existing directory for PATH/PYTHONPATH injection.");
        }
    }
    return Status::Ok();
}

}  // namespace detail
using namespace detail;
Status validate_python_environment_spec(const PythonEnvironmentSpec& spec) {
    if (spec.environment_id.empty()) {
        return python_error(ErrorCode::kInvalidArgument, "Python environment_id is empty",
                            "environment_spec.environment_id",
                            "Use a stable environment id for audit and cache identity.");
    }
    if (contains_nul(spec.environment_id)) {
        return python_error(
            ErrorCode::kInvalidArgument, "Python environment_id contains a NUL byte",
            "environment_spec.environment_id", "Remove embedded NUL bytes from environment_id.");
    }
    if (spec.python_executable.empty()) {
        return python_error(ErrorCode::kInvalidArgument, "Python executable is empty",
                            "python_executable",
                            "Provide an absolute path to a trusted Python interpreter.");
    }
    if (path_has_nul(spec.python_executable)) {
        return python_error(ErrorCode::kInvalidArgument, "Python executable contains a NUL byte",
                            "python_executable",
                            "Remove embedded NUL bytes from the interpreter path.");
    }

    std::error_code ec;
    if (!std::filesystem::exists(spec.python_executable, ec) ||
        !std::filesystem::is_regular_file(spec.python_executable, ec)) {
        return python_error(ErrorCode::kFileNotFound, "Python executable does not exist",
                            "python_executable",
                            "Provide an existing Python interpreter file path.");
    }

    auto status = validate_environment_map(spec.environment, "environment_spec.environment");
    if (!status.ok()) return status;
    status = validate_environment_path_entries(spec.path_entries, "environment_spec.path_entries");
    if (!status.ok()) return status;
    return validate_environment_path_entries(spec.python_path_entries,
                                             "environment_spec.python_path_entries");
}

Result<std::string> python_worker_effective_cache_identity(const PythonWorkerSpec& spec) {
    auto resolved_environment = PythonEnvResolver{}.resolve_worker_environment(spec);
    if (resolved_environment.is_error()) {
        return Result<std::string>::Error(resolved_environment.status());
    }
    auto pipe_status = validate_python_pipe_contract(effective_pipe_contract(spec));
    if (!pipe_status.ok()) return Result<std::string>::Error(std::move(pipe_status));

    const auto& resolved = resolved_environment.value();
    const auto pipe = effective_pipe_contract(spec);
    cache::FingerprintBuilder builder;
    builder.feed_param("kind", "python_worker_effective_cache_identity.v1");
    builder.feed_param("resources.policy", "host-solver-grant.v1:threads=1:memory=268435456");
    builder.feed_param("resources.timeout_millis", spec.timeout.count());
    builder.feed_param("resources.max_output_bytes",
                       static_cast<std::int64_t>(std::min(spec.max_message_bytes, spec.max_stdout_bytes)));
    builder.feed_param("base_cache_identity", spec.cache_identity);
    builder.feed_param("environment_id", resolved.environment_id);
    builder.feed_param("environment_fingerprint", resolved.fingerprint);
    builder.feed_param("python_executable", resolved.python_executable.string());
    builder.feed_param("worker_script", canonical_existing_path(spec.worker_script).string());
    builder.feed_param("output_pin_id", spec.output_pin_id);
    builder.feed_param("protocol_version", spec.protocol_version);
    builder.feed_param("pipe.transport", pipe.transport);
    builder.feed_param("pipe.framing", pipe.framing);
    builder.feed_param("pipe.encoding", pipe.encoding);
    builder.feed_param("pipe.stderr_policy", pipe.stderr_policy);
    builder.feed_param("pipe.max_message_bytes", static_cast<std::int64_t>(pipe.max_message_bytes));
    for (std::size_t index = 0; index < spec.arguments.size(); ++index) {
        builder.feed_param("arguments." + std::to_string(index), spec.arguments[index]);
    }

    auto fingerprint = builder.finalize_checked();
    if (fingerprint.is_error()) return Result<std::string>::Error(fingerprint.status());
    return Result<std::string>::Ok(spec.cache_identity +
                                   ":python-worker:" + fingerprint.value().to_hex());
}

Result<PythonResolvedEnvironment> PythonEnvResolver::resolve(
    const PythonEnvironmentSpec& spec) const {
    auto status = validate_python_environment_spec(spec);
    if (!status.ok()) return Result<PythonResolvedEnvironment>::Error(std::move(status));

    PythonResolvedEnvironment resolved;
    resolved.environment_id = spec.environment_id;
    resolved.python_executable = canonical_existing_path(spec.python_executable);
    resolved.environment = spec.environment;
    prepend_environment_path(resolved.environment, "PATH", spec.path_entries);
    prepend_environment_path(resolved.environment, "PYTHONPATH", spec.python_path_entries);
    resolved.fingerprint = environment_fingerprint(resolved);
    return Result<PythonResolvedEnvironment>::Ok(std::move(resolved));
}

Result<PythonResolvedEnvironment> PythonEnvResolver::resolve_worker_environment(
    const PythonWorkerSpec& spec) const {
    return resolve(effective_environment_spec(spec));
}

Status validate_python_worker_spec(const PythonWorkerSpec& spec) {
    auto environment_status = validate_environment_map(spec.environment, "environment");
    if (!environment_status.ok()) return environment_status;

    auto resolved_environment = PythonEnvResolver{}.resolve_worker_environment(spec);
    if (resolved_environment.is_error()) return resolved_environment.status();

    std::error_code ec;
    if (spec.worker_script.empty()) {
        return python_error(ErrorCode::kInvalidArgument, "Python worker_script is empty",
                            "worker_script", "Provide a trusted Python worker script path.");
    }
    if (path_has_nul(spec.worker_script)) {
        return python_error(ErrorCode::kInvalidArgument, "Python worker_script contains a NUL byte",
                            "worker_script",
                            "Remove embedded NUL bytes from the worker script path.");
    }
    if (!std::filesystem::exists(spec.worker_script, ec) ||
        !std::filesystem::is_regular_file(spec.worker_script, ec)) {
        return python_error(ErrorCode::kFileNotFound, "Python worker_script does not exist",
                            "worker_script", "Provide an existing worker script path.");
    }
    auto pipe_status = validate_python_pipe_contract(spec.pipe_contract);
    if (!pipe_status.ok()) return pipe_status;
    auto pipe_contract = effective_pipe_contract(spec);
    pipe_status = validate_python_pipe_contract(pipe_contract);
    if (!pipe_status.ok()) return pipe_status;
    if (spec.output_pin_id.empty()) {
        return python_error(ErrorCode::kInvalidArgument, "Python output_pin_id is empty",
                            "output_pin_id",
                            "Bind worker output to a declared ExecutionPlan output pin.");
    }
    if (contains_nul(spec.output_pin_id)) {
        return python_error(ErrorCode::kInvalidArgument, "Python output_pin_id contains a NUL byte",
                            "output_pin_id", "Remove embedded NUL bytes from output_pin_id.");
    }
    if (spec.cache_identity.empty()) {
        return python_error(ErrorCode::kInvalidArgument, "Python cache_identity is empty",
                            "cache_identity",
                            "Use a stable worker spec digest or semantic version.");
    }
    if (contains_nul(spec.cache_identity)) {
        return python_error(ErrorCode::kInvalidArgument,
                            "Python cache_identity contains a NUL byte", "cache_identity",
                            "Remove embedded NUL bytes from cache_identity.");
    }
    if (spec.timeout <= std::chrono::milliseconds::zero() || spec.timeout > kMaxTimeout) {
        return python_error(ErrorCode::kInvalidArgument,
                            "Python worker timeout is outside allowed bounds", "timeout",
                            "Use a positive timeout no larger than 24 hours.");
    }
    if (spec.max_stdout_bytes == 0U || spec.max_stderr_bytes == 0U ||
        spec.max_message_bytes == 0U) {
        return python_error(ErrorCode::kInvalidArgument,
                            "Python worker byte limits must be positive", "max_bytes",
                            "Set positive stdout, stderr, and protocol message byte limits.");
    }
    for (std::size_t index = 0; index < spec.arguments.size(); ++index) {
        if (contains_nul(spec.arguments[index])) {
            return python_error(ErrorCode::kInvalidArgument,
                                "Python worker argument contains a NUL byte",
                                "arguments." + std::to_string(index),
                                "Remove embedded NUL bytes from worker arguments.");
        }
    }
    if (!spec.allow_path_traversal) {
        for (std::size_t index = 0; index < spec.allowed_artifact_roots.size(); ++index) {
            if (path_has_parent_ref(spec.allowed_artifact_roots[index]) ||
                path_has_nul(spec.allowed_artifact_roots[index])) {
                return python_error(ErrorCode::kInvalidArgument,
                                    "Python allowed artifact root is invalid",
                                    "allowed_artifact_roots." + std::to_string(index),
                                    "Use normalized trusted artifact root paths.");
            }
        }
    }
    return Status::Ok();
}

}  // namespace openocean::python
