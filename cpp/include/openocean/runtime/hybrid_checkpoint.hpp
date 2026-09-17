#pragma once

#include <cstdint>
#include <filesystem>
#include <map>
#include <string>
#include <string_view>
#include <vector>

#include "openocean/base/result.hpp"
#include "openocean/runtime/runtime_addresses.hpp"

namespace openocean::compiler {
struct ExecutionPlan;
}

namespace openocean::runtime {

inline constexpr std::string_view kHybridCheckpointFormat = "openocean.hybrid_execution_checkpoint";
inline constexpr std::uint32_t kHybridCheckpointVersion = 5;

struct HybridLoopCheckpoint {
    std::string node_id;
    ContextAddress parent = ContextAddress::root();
    nlohmann::json items = nlohmann::json::array();
    std::uint64_t index = 0;
    std::uint64_t elapsed_ms = 0;
};

struct HybridParallelJoinCheckpoint {
    std::string group_id;
    ContextAddress parent = ContextAddress::root();
    std::vector<std::string> arrived_branch_ids;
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
    std::optional<ExecutionToken> pending_call;
    std::string language_checkpoint_json;
    std::vector<HybridLoopCheckpoint> loops;
    std::vector<HybridParallelJoinCheckpoint> parallel_joins;
    std::map<DataAddress, std::vector<std::uint8_t>> scoped_data;
    std::vector<std::string> succeeded_nodes;
    std::vector<std::string> handled_failure_nodes;
    bool nested_recovery = false;
    std::string payload_digest;
};

inline constexpr std::uint32_t kLanguageCheckpointVersion = 2;

struct LanguageFrameCheckpoint {
    std::string asset_id;
    std::string asset_digest;
    std::string frame_id;
    std::string call_site_path;
    ContextAddress instance_key = ContextAddress::root();
    std::uint64_t invocation = 0;
    std::uint64_t next_node = 0;
    bool finished = false;
    bool completed_with_recovery = false;
    std::string waiting_node_id;
    std::map<std::string, std::vector<std::uint8_t>> inputs;
    std::map<std::string, std::vector<std::uint8_t>> outputs;
    std::string hybrid_checkpoint_json;
    std::uint64_t owned_node_begin = 0;
    std::map<StateAddress, std::vector<std::uint8_t>> previous_state;
    std::vector<StateAddress> absent_state;
};

struct LanguageFrameSource {
    std::string asset_id;
    std::string display_path;
    ContextAddress instance = ContextAddress::root();
    std::uint64_t invocation = 0;
};
void to_json(nlohmann::json&, const LanguageFrameSource&);
void from_json(const nlohmann::json&, LanguageFrameSource&);

struct LanguageExecutionCheckpoint {
    std::string format = "openocean.language_execution_checkpoint";
    std::uint32_t version = kLanguageCheckpointVersion;
    std::string source_run_id;
    std::string program_identity;
    std::string program_digest;
    std::vector<LanguageFrameCheckpoint> frames;
    std::vector<std::string> owned_node_ids;
    std::map<std::string, LanguageFrameSource> owned_frame_sources;
    std::map<DataAddress, std::vector<std::uint8_t>> scoped_data;
    std::map<StateAddress, std::vector<std::uint8_t>> pending_state;
    std::map<StateAddress, std::vector<std::uint8_t>> committed_state;
    std::map<StateAddress, std::uint64_t> invocation_counters;
    std::string payload_digest;
};

[[nodiscard]] Result<std::string> serialize_language_checkpoint(
    const LanguageExecutionCheckpoint&) noexcept;
[[nodiscard]] Result<LanguageExecutionCheckpoint> parse_language_checkpoint(
    std::string_view) noexcept;

[[nodiscard]] std::string hybrid_version_lock_digest(const compiler::ExecutionPlan& plan);
[[nodiscard]] Result<std::string> serialize_hybrid_checkpoint(
    const HybridExecutionCheckpoint& checkpoint) noexcept;
[[nodiscard]] Result<HybridExecutionCheckpoint> parse_hybrid_checkpoint(
    std::string_view json_text) noexcept;
[[nodiscard]] Status write_hybrid_checkpoint(const std::filesystem::path& path,
                                             const HybridExecutionCheckpoint& checkpoint) noexcept;
[[nodiscard]] Result<HybridExecutionCheckpoint> read_hybrid_checkpoint(
    const std::filesystem::path& path) noexcept;

}  // namespace openocean::runtime
