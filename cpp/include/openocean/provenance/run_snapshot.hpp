#pragma once
/// @file run_snapshot.hpp
/// @brief M11 provenance RunSnapshot data model and event builder.

#include "openocean/diagnostics/diagnostic.hpp"
#include "openocean/diagnostics/diagnostic_sink.hpp"
#include "openocean/runtime/execution_event.hpp"

#include <nlohmann/json_fwd.hpp>

#include <cstdint>
#include <map>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>
#include <optional>

namespace openocean {
namespace provenance {

inline constexpr std::uint32_t kRunSnapshotSchemaVersion = 4;

enum class RunOutcome : std::uint8_t {
    kUnknown = 0,
    kSucceeded,
    kCompletedWithRecovery,
    kFailed,
    kCancelled,
    kPaused,
};

[[nodiscard]] std::string_view to_string(RunOutcome outcome) noexcept;
[[nodiscard]] RunOutcome run_outcome_from_string(std::string_view text) noexcept;

struct RunMetadata {
    std::uint32_t schema_version = kRunSnapshotSchemaVersion;
    std::string run_id;
    std::string graph_id;
    std::string plan_id;
    std::string workflow_name;
    std::int64_t started_unix_millis = 0;
    std::int64_t finished_unix_millis = 0;
    RunOutcome outcome = RunOutcome::kUnknown;

    [[nodiscard]] bool operator==(const RunMetadata& rhs) const noexcept;
};

struct NodeExecutionRecord {
    runtime::TaskId task_id = 0;
    std::string node_id;
    std::string manifest_node_id;
    std::string plugin_id;
    std::string schema_id;
    std::string type_id;
    std::string adapter_id;
    std::string dataset_mapping_id;
    std::string node_name;
    bool started = false;
    bool completed = false;
    bool failed = false;
    bool failure_handled = false;
    bool cancelled = false;
    bool skipped_by_cache = false;
    bool skipped_by_resume = false;
    bool skipped_by_control = false;
    std::string cache_key;
    std::string message;
    std::int64_t started_unix_millis = 0;
    std::int64_t finished_unix_millis = 0;
    std::map<std::string, std::string> attributes;

    [[nodiscard]] bool operator==(const NodeExecutionRecord& rhs) const noexcept;
};

struct DiagnosticRecord {
    diagnostics::Severity severity = diagnostics::Severity::kError;
    std::string code;
    std::string message;
    std::string run_id;
    std::string node_id;
    std::string pin_id;
    std::string field_path;
    std::string suggestion;

    std::string asset_id{};
    std::string call_site_path{};

    [[nodiscard]] bool operator==(const DiagnosticRecord& rhs) const noexcept;
};

struct CacheRecord {
    std::string node_id;
    std::string cache_key;
    std::string outcome;
    std::string message;
    std::int64_t timestamp_unix_millis = 0;

    [[nodiscard]] bool operator==(const CacheRecord& rhs) const noexcept;
};

struct EnvironmentSnapshot {
    std::map<std::string, std::string> values;

    [[nodiscard]] bool operator==(const EnvironmentSnapshot& rhs) const noexcept;
};

struct InputDigest {
    std::string id;
    std::string node_id;
    std::string pin_id;
    std::string digest;
    std::string content_type;
    std::string schema_id;
    std::uint64_t size_bytes = 0;
    std::string artifact_uri;

    [[nodiscard]] bool operator==(const InputDigest& rhs) const noexcept;
};

struct OutputDigest {
    std::string id;
    std::string node_id;
    std::string pin_id;
    std::string digest;
    std::string content_type;
    std::string schema_id;
    std::uint64_t size_bytes = 0;
    std::string artifact_uri;

    [[nodiscard]] bool operator==(const OutputDigest& rhs) const noexcept;
};

struct SimulationSnapshotSummary {
    std::string state;
    std::uint64_t processed_events = 0;
    std::uint64_t emitted_events = 0;
    std::uint64_t pending_events = 0;
    std::optional<std::int64_t> current_time_ns;
    std::string checkpoint_path;
    std::string external_event_log_path;
    std::string external_event_log_digest;

    [[nodiscard]] bool operator==(const SimulationSnapshotSummary&) const = default;
};

struct RunSnapshot {
    RunMetadata metadata;
    EnvironmentSnapshot environment;
    std::vector<NodeExecutionRecord> nodes;
    std::vector<DiagnosticRecord> diagnostics;
    std::vector<CacheRecord> cache_records;
    std::vector<InputDigest> inputs;
    std::vector<OutputDigest> outputs;
    std::optional<SimulationSnapshotSummary> simulation;
    std::map<std::string, std::string> attributes;

    [[nodiscard]] bool operator==(const RunSnapshot& rhs) const noexcept;
};

[[nodiscard]] bool is_sensitive_environment_key(std::string_view key) noexcept;
[[nodiscard]] std::string redact_environment_value(std::string_view key, std::string value);

class RunSnapshotBuilder {
public:
    explicit RunSnapshotBuilder(std::string run_id = {},
                                std::string graph_id = {},
                                std::string plan_id = {});

    RunSnapshotBuilder(const RunSnapshotBuilder&) = delete;
    RunSnapshotBuilder& operator=(const RunSnapshotBuilder&) = delete;

    void set_workflow_name(std::string workflow_name);
    void set_environment_value(std::string key, std::string value);
    void record_event(const runtime::ExecutionEvent& event);
    void record_diagnostic(const diagnostics::Diagnostic& diagnostic);
    void record_diagnostics(const diagnostics::DiagnosticSink& sink);

    [[nodiscard]] RunSnapshot snapshot() const;
    [[nodiscard]] RunSnapshot finish(RunOutcome forced_outcome = RunOutcome::kUnknown);

private:
    mutable std::mutex mutex_;
    RunSnapshot snapshot_;
};

void to_json(nlohmann::json& j, const RunMetadata& metadata);
void from_json(const nlohmann::json& j, RunMetadata& metadata);
void to_json(nlohmann::json& j, const NodeExecutionRecord& record);
void from_json(const nlohmann::json& j, NodeExecutionRecord& record);
void to_json(nlohmann::json& j, const DiagnosticRecord& record);
void from_json(const nlohmann::json& j, DiagnosticRecord& record);
void to_json(nlohmann::json& j, const CacheRecord& record);
void from_json(const nlohmann::json& j, CacheRecord& record);
void to_json(nlohmann::json& j, const EnvironmentSnapshot& environment);
void from_json(const nlohmann::json& j, EnvironmentSnapshot& environment);
void to_json(nlohmann::json& j, const InputDigest& digest);
void from_json(const nlohmann::json& j, InputDigest& digest);
void to_json(nlohmann::json& j, const OutputDigest& digest);
void from_json(const nlohmann::json& j, OutputDigest& digest);
void to_json(nlohmann::json& j, const SimulationSnapshotSummary& summary);
void from_json(const nlohmann::json& j, SimulationSnapshotSummary& summary);
void to_json(nlohmann::json& j, const RunSnapshot& snapshot);
void from_json(const nlohmann::json& j, RunSnapshot& snapshot);

}  // namespace provenance
}  // namespace openocean
