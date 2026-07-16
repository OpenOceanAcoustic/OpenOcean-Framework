#pragma once

#include "openocean/base/result.hpp"
#include "openocean/runtime/execution_context.hpp"

#include <cstdint>
#include <filesystem>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace openocean::compiler {
struct ExecutionPlan;
}

namespace openocean::runtime {

inline constexpr std::string_view kHybridCheckpointFormat =
    "openocean.hybrid_execution_checkpoint";
inline constexpr std::uint32_t kHybridCheckpointVersion = 2;

struct HybridLoopCheckpoint {
    std::string node_id;
    ContextAddress parent = ContextAddress::root();
    std::string items_json = "[]";
    std::uint64_t index = 0;
    std::uint64_t elapsed_ms = 0;
};

struct HybridExecutionCheckpoint {
    std::string format = std::string(kHybridCheckpointFormat);
    std::uint32_t version = kHybridCheckpointVersion;
    std::uint32_t context_schema_version = 0;
    std::string source_run_id;
    std::string plan_id;
    std::string plan_digest;
    std::string blueprint_digest;
    std::string version_lock_digest;
    std::uint64_t next_sequence = 0;
    std::uint64_t next_activation_sequence = 0;
    std::uint64_t processed_tokens = 0;
    std::vector<ExecutionToken> pending_tokens;
    std::vector<HybridLoopCheckpoint> loops;
    std::map<std::string, std::vector<std::uint8_t>> scoped_data;
    std::vector<std::string> succeeded_nodes;
    std::vector<std::string> handled_failure_nodes;
    std::string payload_digest;
};

[[nodiscard]] std::string hybrid_version_lock_digest(
    const compiler::ExecutionPlan& plan);
[[nodiscard]] Result<std::string> serialize_hybrid_checkpoint(
    const HybridExecutionCheckpoint& checkpoint) noexcept;
[[nodiscard]] Result<HybridExecutionCheckpoint> parse_hybrid_checkpoint(
    std::string_view json_text) noexcept;
[[nodiscard]] Status write_hybrid_checkpoint(
    const std::filesystem::path& path,
    const HybridExecutionCheckpoint& checkpoint) noexcept;
[[nodiscard]] Result<HybridExecutionCheckpoint> read_hybrid_checkpoint(
    const std::filesystem::path& path) noexcept;

}  // namespace openocean::runtime
