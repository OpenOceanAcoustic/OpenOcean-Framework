#pragma once
#include "openocean/runtime/runtime_addresses.hpp"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <map>
#include <string>
#include <vector>

#include "openocean/base/result.hpp"
#include "openocean/simulation/scheduler.hpp"

namespace openocean::simulation {

inline constexpr const char* kSimulationCheckpointContract = "openocean.simulation_checkpoint";
inline constexpr std::uint32_t kSimulationCheckpointVersion = 3;
inline constexpr std::size_t kDefaultSimulationCheckpointMaxBytes = 16 * 1024 * 1024;
inline constexpr std::size_t kMaxInlineNodeStateBytes = 64 * 1024;

struct NodeStateRecord {
    std::string node_id;
    std::string schema_id;
    std::uint32_t schema_version = 0;
    std::string digest;
    std::vector<std::uint8_t> inline_bytes;
    std::string artifact_descriptor_json;

    [[nodiscard]] bool operator==(const NodeStateRecord&) const = default;
};

struct LanguageStateRecord {
    runtime::StateAddress address;
    std::string schema_id;
    std::string type_id;
    std::string digest;
    std::vector<std::uint8_t> inline_bytes;
    [[nodiscard]] bool operator==(const LanguageStateRecord&) const = default;
};

struct SimulationCheckpoint {
    std::string run_id;
    std::string graph_id;
    std::string plan_id;
    std::string blueprint_digest;
    std::string version_lock_digest;
    std::int64_t current_time_ns = 0;
    std::uint64_t next_sequence = 1;
    std::uint64_t processed_events = 0;
    std::vector<SimulationEvent> pending_events;
    std::map<std::string, std::uint64_t> clock_cursors;
    std::string external_event_log_path;
    std::string external_event_log_digest;
    std::uint64_t external_event_log_cursor = 0;
    std::vector<NodeStateRecord> node_states;
    std::vector<LanguageStateRecord> language_states;
    std::string content_digest;

    [[nodiscard]] Status validate() const;
    [[nodiscard]] bool operator==(const SimulationCheckpoint& rhs) const;
};

[[nodiscard]] Status write_simulation_checkpoint(
    const std::filesystem::path& path, const SimulationCheckpoint& checkpoint,
    std::size_t max_bytes = kDefaultSimulationCheckpointMaxBytes);
[[nodiscard]] Result<SimulationCheckpoint> read_simulation_checkpoint(
    const std::filesystem::path& path,
    std::size_t max_bytes = kDefaultSimulationCheckpointMaxBytes);

}  // namespace openocean::simulation
