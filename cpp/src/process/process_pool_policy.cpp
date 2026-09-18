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
#include <tuple>
#include <utility>

#include "openocean/identity/semantic_value.hpp"
#include "openocean/process/process_pool.hpp"
#include "pool_validation.hpp"
namespace openocean::process {
using namespace detail;
nlohmann::json ProcessPoolKey::to_json_object() const {
    return {{"plugin_id", plugin_id},
            {"plugin_version", plugin_version},
            {"abi_version", abi_version},
            {"manifest_node_id", manifest_node_id},
            {"cache_identity", cache_identity},
            {"executable_digest", executable_digest},
            {"protocol_version", protocol_version},
            {"environment_fingerprint", environment_fingerprint},
            {"generation", generation}};
}
Result<hashing::Digest> ProcessPoolKey::semantic_digest() const {
    return identity::fingerprint_value("openocean.process_pool_key.v2", to_json_object());
}
std::string ProcessPoolKey::to_string() const { return to_json_object().dump(); }

bool ProcessPoolKey::operator==(const ProcessPoolKey& rhs) const noexcept {
    return plugin_id == rhs.plugin_id && plugin_version == rhs.plugin_version &&
           abi_version == rhs.abi_version && manifest_node_id == rhs.manifest_node_id &&
           cache_identity == rhs.cache_identity && executable_digest == rhs.executable_digest &&
           protocol_version == rhs.protocol_version &&
           environment_fingerprint == rhs.environment_fingerprint && generation == rhs.generation;
}

bool ProcessPoolKey::operator<(const ProcessPoolKey& rhs) const noexcept {
    // Human-readable delimiters are not an injective identity encoding.
    return std::tie(plugin_id, plugin_version, abi_version, manifest_node_id, cache_identity,
                    executable_digest, protocol_version, environment_fingerprint, generation) <
           std::tie(rhs.plugin_id, rhs.plugin_version, rhs.abi_version, rhs.manifest_node_id,
                    rhs.cache_identity, rhs.executable_digest, rhs.protocol_version,
                    rhs.environment_fingerprint, rhs.generation);
}

Status validate_process_worker_spec(const ProcessWorkerSpec& spec) {
    if (spec.executable.empty() || contains_nul(spec.executable.string()) ||
        path_has_parent_ref(spec.executable)) {
        return process_error(
            ErrorCode::kInvalidArgument, "process worker executable path is invalid", "executable",
            "Use an existing executable path without NUL bytes or parent traversal.");
    }
    std::error_code ec;
    if (!std::filesystem::is_regular_file(spec.executable, ec) || ec) {
        return process_error(ErrorCode::kFileNotFound, "process worker executable does not exist",
                             "executable",
                             "Build or install the worker executable before pooling it.");
    }
    if (spec.pool_root.empty() || contains_nul(spec.pool_root.string()) ||
        path_has_parent_ref(spec.pool_root)) {
        return process_error(
            ErrorCode::kInvalidArgument, "process pool root is invalid", "pool_root",
            "Use a writable directory root without NUL bytes or parent traversal.");
    }
    if (!supported_process_protocol(spec.protocol_version)) {
        return process_error(ErrorCode::kPluginVersionMismatch,
                             "unsupported process worker protocol", "protocol_version",
                             "Use openocean.process_worker.v1, openocean.process_worker.v2, "
                             "openocean.process_worker.v3, or openocean.process_worker.v4.");
    }
    const auto positive_timeout = [](std::chrono::milliseconds value) {
        return value > std::chrono::milliseconds::zero() && value <= kMaxTimeout;
    };
    if (!positive_timeout(spec.init_timeout) || !positive_timeout(spec.run_timeout) ||
        !positive_timeout(spec.control_timeout)) {
        return process_error(ErrorCode::kInvalidArgument,
                             "process worker timeout is outside allowed bounds", "timeout",
                             "Use positive timeouts no larger than 24 hours.");
    }
    if (spec.max_stdout_bytes == 0U || spec.max_stderr_bytes == 0U ||
        spec.max_message_bytes == 0U) {
        return process_error(ErrorCode::kInvalidArgument,
                             "process worker byte limits must be positive", "max_message_bytes",
                             "Set positive stdout, stderr, and message limits.");
    }
    for (const auto& [key, value] : spec.environment) {
        if (key.empty() || contains_nul(key) || contains_nul(value) ||
            key.find('=') != std::string::npos) {
            return process_error(
                ErrorCode::kInvalidArgument, "process worker environment entry is invalid",
                "environment." + key, "Use non-empty keys without '=' or embedded NUL bytes.");
        }
    }
    return Status::Ok();
}

Status validate_process_pool_key(const ProcessPoolKey& key) {
    if (key.plugin_id.empty() || key.plugin_version.empty() || key.abi_version.empty() ||
        key.manifest_node_id.empty() || key.cache_identity.empty() ||
        key.executable_digest.empty() || key.protocol_version.empty() ||
        key.environment_fingerprint.empty()) {
        return process_error(ErrorCode::kInvalidArgument,
                             "process pool key contains empty identity fields", "pool_key",
                             "Include plugin, ABI, node, cache, executable, protocol, environment, "
                             "and generation facts.");
    }
    const std::array<const std::string*, 8> fields{
        &key.plugin_id,        &key.plugin_version,         &key.abi_version,
        &key.manifest_node_id, &key.cache_identity,         &key.executable_digest,
        &key.protocol_version, &key.environment_fingerprint};
    if (std::any_of(fields.begin(), fields.end(),
                    [](const auto* value) { return contains_nul(*value); })) {
        return process_error(ErrorCode::kInvalidArgument, "process pool key contains a NUL byte",
                             "pool_key", "Remove embedded NUL bytes from pool identity fields.");
    }
    if (!supported_process_protocol(key.protocol_version)) {
        return process_error(ErrorCode::kPluginVersionMismatch,
                             "process pool key protocol is unsupported", "protocol_version",
                             "Use openocean.process_worker.v1, openocean.process_worker.v2, "
                             "openocean.process_worker.v3, or openocean.process_worker.v4.");
    }
    return Status::Ok();
}

Status validate_process_pool_policy(const ProcessPoolPolicy& policy) {
    if (policy.max_workers == 0U) {
        return process_error(ErrorCode::kInvalidArgument,
                             "process pool max_workers must be positive", "max_workers",
                             "Allow at least one worker per pool key.");
    }
    if (policy.lease_timeout <= std::chrono::milliseconds::zero() ||
        policy.lease_timeout > kMaxTimeout) {
        return process_error(
            ErrorCode::kInvalidArgument, "process pool lease_timeout is outside allowed bounds",
            "lease_timeout", "Use a positive lease timeout no larger than 24 hours.");
    }
    if (policy.max_requests_per_worker == 0U) {
        return process_error(ErrorCode::kInvalidArgument,
                             "process pool max_requests_per_worker must be positive",
                             "max_requests_per_worker", "Set a finite positive recycle limit.");
    }
    return Status::Ok();
}

std::map<std::string, std::string> process_pool_snapshot_attributes(
    const ProcessPoolKey& key, const ProcessRunResult& result) {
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
