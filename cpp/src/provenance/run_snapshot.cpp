#include "openocean/provenance/run_snapshot.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <chrono>
#include <cctype>
#include <cstdint>
#include <iterator>
#include <string>
#include <utility>

namespace openocean {
namespace provenance {

namespace {

std::int64_t unix_millis(std::chrono::system_clock::time_point timestamp) {
    if (timestamp.time_since_epoch() == std::chrono::system_clock::duration::zero()) {
        timestamp = std::chrono::system_clock::now();
    }
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               timestamp.time_since_epoch()).count();
}

std::string lower_copy(std::string_view text) {
    std::string out;
    out.reserve(text.size());
    for (char ch : text) {
        const auto byte = static_cast<unsigned char>(ch);
        out.push_back(static_cast<char>(std::tolower(byte)));
    }
    return out;
}

bool contains_sensitive_token(std::string_view key) {
    const auto lowered = lower_copy(key);
    return lowered.find("password") != std::string::npos ||
           lowered.find("secret") != std::string::npos ||
           lowered.find("token") != std::string::npos ||
           lowered.find("api_key") != std::string::npos ||
           lowered.find("apikey") != std::string::npos ||
           lowered.find("credential") != std::string::npos;
}

std::string string_or(const nlohmann::json& j,
                      const char* key,
                      std::string fallback = {}) {
    auto it = j.find(key);
    if (it == j.end() || !it->is_string()) return fallback;
    return it->get<std::string>();
}

bool bool_or(const nlohmann::json& j, const char* key, bool fallback = false) {
    auto it = j.find(key);
    if (it == j.end() || !it->is_boolean()) return fallback;
    return it->get<bool>();
}

std::int64_t int64_or(const nlohmann::json& j,
                      const char* key,
                      std::int64_t fallback = 0) {
    auto it = j.find(key);
    if (it == j.end() || !it->is_number_integer()) return fallback;
    return it->get<std::int64_t>();
}

std::uint64_t uint64_or(const nlohmann::json& j,
                        const char* key,
                        std::uint64_t fallback = 0) {
    auto it = j.find(key);
    if (it == j.end() || !it->is_number_unsigned()) return fallback;
    return it->get<std::uint64_t>();
}

std::uint32_t uint32_or(const nlohmann::json& j,
                        const char* key,
                        std::uint32_t fallback = 0) {
    auto it = j.find(key);
    if (it == j.end() || !it->is_number_unsigned()) return fallback;
    return it->get<std::uint32_t>();
}

std::map<std::string, std::string> string_map_or(const nlohmann::json& j, const char* key) {
    std::map<std::string, std::string> values;
    auto it = j.find(key);
    if (it == j.end() || !it->is_object()) return values;
    for (auto item = it->begin(); item != it->end(); ++item) {
        if (item.value().is_string()) {
            values.emplace(item.key(), item.value().get<std::string>());
        }
    }
    return values;
}

template <typename T>
std::vector<T> record_array_or(const nlohmann::json& j, const char* key) {
    std::vector<T> values;
    auto it = j.find(key);
    if (it == j.end() || !it->is_array()) return values;
    values.reserve(it->size());
    for (const auto& item : *it) {
        if (!item.is_object()) continue;
        T value;
        from_json(item, value);
        values.push_back(std::move(value));
    }
    return values;
}

diagnostics::Severity severity_from_string(std::string_view text) noexcept {
    if (text == "debug") return diagnostics::Severity::kDebug;
    if (text == "info") return diagnostics::Severity::kInfo;
    if (text == "warning") return diagnostics::Severity::kWarning;
    if (text == "fatal") return diagnostics::Severity::kFatal;
    return diagnostics::Severity::kError;
}

DiagnosticRecord diagnostic_record_from(const diagnostics::Diagnostic& diagnostic) {
    DiagnosticRecord record;
    record.severity = diagnostic.severity;
    record.code = diagnostic.code;
    record.message = diagnostic.message;
    record.run_id = diagnostic.run_id;
    record.node_id = diagnostic.node_id;
    record.pin_id = diagnostic.pin_id;
    record.field_path = diagnostic.field_path;
    record.suggestion = diagnostic.suggestion;
    record.asset_id = diagnostic.asset_id;
    record.call_site_path = diagnostic.call_site_path;
    return record;
}

bool is_error_or_fatal(diagnostics::Severity severity) noexcept {
    return severity == diagnostics::Severity::kError ||
           severity == diagnostics::Severity::kFatal;
}

bool has_failed_fact(const RunSnapshot& snapshot) noexcept {
    for (const auto& node : snapshot.nodes) {
        if (node.failed && !node.failure_handled) return true;
    }
    for (const auto& diagnostic : snapshot.diagnostics) {
        if (is_error_or_fatal(diagnostic.severity)) return true;
    }
    return false;
}

bool has_handled_failure_fact(const RunSnapshot& snapshot) noexcept {
    return std::any_of(snapshot.nodes.begin(), snapshot.nodes.end(),
                       [](const NodeExecutionRecord& node) {
                           return node.failed && node.failure_handled;
                       });
}

bool has_cancelled_fact(const RunSnapshot& snapshot) noexcept {
    for (const auto& node : snapshot.nodes) {
        if (node.cancelled) return true;
    }
    return snapshot.metadata.outcome == RunOutcome::kCancelled;
}

bool has_paused_fact(const RunSnapshot& snapshot) noexcept {
    return snapshot.metadata.outcome == RunOutcome::kPaused;
}

bool has_success_fact(const RunSnapshot& snapshot) noexcept {
    for (const auto& node : snapshot.nodes) {
        if (node.completed || node.skipped_by_cache || node.skipped_by_resume ||
            node.skipped_by_control) return true;
    }
    return snapshot.metadata.outcome == RunOutcome::kSucceeded;
}

std::string fallback_node_id(const runtime::ExecutionEvent& event) {
    if (!event.node_id.empty()) return event.node_id;
    if (event.task_id != 0) return "task-" + std::to_string(event.task_id);
    return {};
}

NodeExecutionRecord& node_record_for(RunSnapshot& snapshot,
                                     const runtime::ExecutionEvent& event) {
    const auto node_id = fallback_node_id(event);
    auto it = std::find_if(snapshot.nodes.begin(), snapshot.nodes.end(),
                           [&](const NodeExecutionRecord& record) {
                               // Nested schedulers may reuse a task number. An explicit
                               // instance node identity always takes precedence.
                               if (!event.node_id.empty()) return record.node_id == event.node_id;
                               if (!node_id.empty() && record.node_id == node_id) return true;
                               return event.task_id != 0 && record.task_id == event.task_id;
                           });
    if (it == snapshot.nodes.end()) {
        NodeExecutionRecord record;
        record.task_id = event.task_id;
        record.node_id = node_id;
        snapshot.nodes.push_back(std::move(record));
        it = std::prev(snapshot.nodes.end());
    }

    if (it->task_id == 0) it->task_id = event.task_id;
    if (!event.node_id.empty()) it->node_id = event.node_id;
    if (!event.manifest_node_id.empty()) it->manifest_node_id = event.manifest_node_id;
    if (!event.plugin_id.empty()) it->plugin_id = event.plugin_id;
    if (!event.schema_id.empty()) it->schema_id = event.schema_id;
    if (!event.type_id.empty()) it->type_id = event.type_id;
    if (!event.adapter_id.empty()) it->adapter_id = event.adapter_id;
    if (!event.dataset_mapping_id.empty()) it->dataset_mapping_id = event.dataset_mapping_id;
    if (!event.node_name.empty()) it->node_name = event.node_name;
    if (!event.message.empty()) it->message = event.message;
    return *it;
}

void remember_runtime_ids(RunSnapshot& snapshot, const runtime::ExecutionEvent& event) {
    // A child frame's local plan must not replace the enclosing run identity.
    if (snapshot.metadata.run_id.empty()) snapshot.metadata.run_id = event.run_id;
    if (snapshot.metadata.graph_id.empty()) snapshot.metadata.graph_id = event.graph_id;
    if (snapshot.metadata.plan_id.empty()) snapshot.metadata.plan_id = event.plan_id;
}

bool cache_record_exists(const RunSnapshot& snapshot,
                         std::string_view node_id,
                         std::string_view cache_key) noexcept {
    return std::any_of(snapshot.cache_records.begin(), snapshot.cache_records.end(),
                       [&](const CacheRecord& record) {
                           return record.node_id == node_id && record.cache_key == cache_key;
                       });
}

RunOutcome infer_outcome(const RunSnapshot& snapshot) noexcept {
    if (has_failed_fact(snapshot)) return RunOutcome::kFailed;
    if (has_cancelled_fact(snapshot)) return RunOutcome::kCancelled;
    if (has_paused_fact(snapshot)) return RunOutcome::kPaused;
    if (has_handled_failure_fact(snapshot)) return RunOutcome::kCompletedWithRecovery;
    if (has_success_fact(snapshot)) return RunOutcome::kSucceeded;
    return snapshot.metadata.outcome;
}

}  // namespace

std::string_view to_string(RunOutcome outcome) noexcept {
    switch (outcome) {
    case RunOutcome::kSucceeded: return "succeeded";
    case RunOutcome::kCompletedWithRecovery: return "completed_with_recovery";
    case RunOutcome::kFailed: return "failed";
    case RunOutcome::kCancelled: return "cancelled";
    case RunOutcome::kPaused: return "paused";
    case RunOutcome::kUnknown: return "unknown";
    }
    return "unknown";
}

RunOutcome run_outcome_from_string(std::string_view text) noexcept {
    if (text == "succeeded") return RunOutcome::kSucceeded;
    if (text == "completed_with_recovery") return RunOutcome::kCompletedWithRecovery;
    if (text == "failed") return RunOutcome::kFailed;
    if (text == "cancelled") return RunOutcome::kCancelled;
    if (text == "paused") return RunOutcome::kPaused;
    return RunOutcome::kUnknown;
}

bool RunMetadata::operator==(const RunMetadata& rhs) const noexcept {
    return schema_version == rhs.schema_version &&
           run_id == rhs.run_id &&
           graph_id == rhs.graph_id &&
           plan_id == rhs.plan_id &&
           workflow_name == rhs.workflow_name &&
           started_unix_millis == rhs.started_unix_millis &&
           finished_unix_millis == rhs.finished_unix_millis &&
           outcome == rhs.outcome;
}

bool NodeExecutionRecord::operator==(const NodeExecutionRecord& rhs) const noexcept {
    return task_id == rhs.task_id &&
           node_id == rhs.node_id &&
           manifest_node_id == rhs.manifest_node_id &&
           plugin_id == rhs.plugin_id &&
           schema_id == rhs.schema_id &&
           type_id == rhs.type_id &&
           adapter_id == rhs.adapter_id &&
           dataset_mapping_id == rhs.dataset_mapping_id &&
           node_name == rhs.node_name &&
           started == rhs.started &&
           completed == rhs.completed &&
           failed == rhs.failed &&
           failure_handled == rhs.failure_handled &&
           cancelled == rhs.cancelled &&
           skipped_by_cache == rhs.skipped_by_cache &&
           skipped_by_resume == rhs.skipped_by_resume &&
           skipped_by_control == rhs.skipped_by_control &&
           cache_key == rhs.cache_key &&
           message == rhs.message &&
           started_unix_millis == rhs.started_unix_millis &&
           finished_unix_millis == rhs.finished_unix_millis &&
           attributes == rhs.attributes;
}

bool DiagnosticRecord::operator==(const DiagnosticRecord& rhs) const noexcept {
    return severity == rhs.severity &&
           code == rhs.code &&
           message == rhs.message &&
           run_id == rhs.run_id &&
           node_id == rhs.node_id &&
           pin_id == rhs.pin_id &&
           field_path == rhs.field_path &&
           suggestion == rhs.suggestion &&
           asset_id == rhs.asset_id &&
           call_site_path == rhs.call_site_path;
}

bool CacheRecord::operator==(const CacheRecord& rhs) const noexcept {
    return node_id == rhs.node_id &&
           cache_key == rhs.cache_key &&
           outcome == rhs.outcome &&
           message == rhs.message &&
           timestamp_unix_millis == rhs.timestamp_unix_millis;
}

bool EnvironmentSnapshot::operator==(const EnvironmentSnapshot& rhs) const noexcept {
    return values == rhs.values;
}

bool InputDigest::operator==(const InputDigest& rhs) const noexcept {
    return id == rhs.id &&
           node_id == rhs.node_id &&
           pin_id == rhs.pin_id &&
           digest == rhs.digest &&
           content_type == rhs.content_type &&
           schema_id == rhs.schema_id &&
           size_bytes == rhs.size_bytes &&
           artifact_uri == rhs.artifact_uri;
}

bool OutputDigest::operator==(const OutputDigest& rhs) const noexcept {
    return id == rhs.id &&
           node_id == rhs.node_id &&
           pin_id == rhs.pin_id &&
           digest == rhs.digest &&
           content_type == rhs.content_type &&
           schema_id == rhs.schema_id &&
           size_bytes == rhs.size_bytes &&
           artifact_uri == rhs.artifact_uri;
}

bool RunSnapshot::operator==(const RunSnapshot& rhs) const noexcept {
    return metadata == rhs.metadata &&
           environment == rhs.environment &&
           nodes == rhs.nodes &&
           diagnostics == rhs.diagnostics &&
           cache_records == rhs.cache_records &&
           inputs == rhs.inputs &&
           outputs == rhs.outputs &&
           simulation == rhs.simulation &&
           attributes == rhs.attributes;
}

bool is_sensitive_environment_key(std::string_view key) noexcept {
    return contains_sensitive_token(key);
}

std::string redact_environment_value(std::string_view key, std::string value) {
    if (is_sensitive_environment_key(key)) return "<redacted>";
    return value;
}

RunSnapshotBuilder::RunSnapshotBuilder(std::string run_id,
                                       std::string graph_id,
                                       std::string plan_id) {
    snapshot_.metadata.schema_version = kRunSnapshotSchemaVersion;
    snapshot_.metadata.run_id = std::move(run_id);
    snapshot_.metadata.graph_id = std::move(graph_id);
    snapshot_.metadata.plan_id = std::move(plan_id);
}

void RunSnapshotBuilder::set_workflow_name(std::string workflow_name) {
    std::lock_guard<std::mutex> lock(mutex_);
    snapshot_.metadata.workflow_name = std::move(workflow_name);
}

void RunSnapshotBuilder::set_environment_value(std::string key, std::string value) {
    const auto redacted = redact_environment_value(key, std::move(value));
    std::lock_guard<std::mutex> lock(mutex_);
    snapshot_.environment.values[std::move(key)] = redacted;
}

void RunSnapshotBuilder::record_event(const runtime::ExecutionEvent& event) {
    const auto timestamp = unix_millis(event.timestamp);
    std::lock_guard<std::mutex> lock(mutex_);
    remember_runtime_ids(snapshot_, event);

    switch (event.type) {
    case runtime::ExecutionEvent::Type::kRunStarted:
        if (snapshot_.metadata.started_unix_millis == 0) {
            snapshot_.metadata.started_unix_millis = timestamp;
        }
        if (!event.message.empty()) snapshot_.metadata.workflow_name = event.message;
        return;
    case runtime::ExecutionEvent::Type::kRunCompleted:
        snapshot_.metadata.finished_unix_millis = timestamp;
        if (!has_failed_fact(snapshot_) && !has_cancelled_fact(snapshot_) && !has_paused_fact(snapshot_)) {
            snapshot_.metadata.outcome = has_handled_failure_fact(snapshot_)
                ? RunOutcome::kCompletedWithRecovery
                : RunOutcome::kSucceeded;
        }
        return;
    case runtime::ExecutionEvent::Type::kRunFailed:
        snapshot_.metadata.finished_unix_millis = timestamp;
        snapshot_.metadata.outcome = RunOutcome::kFailed;
        return;
    case runtime::ExecutionEvent::Type::kRunCancelled:
        snapshot_.metadata.finished_unix_millis = timestamp;
        if (!has_failed_fact(snapshot_)) {
            snapshot_.metadata.outcome = RunOutcome::kCancelled;
        }
        return;
    case runtime::ExecutionEvent::Type::kRunPaused:
        snapshot_.metadata.finished_unix_millis = timestamp;
        if (!has_failed_fact(snapshot_) && !has_cancelled_fact(snapshot_)) {
            snapshot_.metadata.outcome = RunOutcome::kPaused;
            if (!event.message.empty()) {
                snapshot_.attributes["lifecycle.pause.reason"] = event.message;
            }
        }
        return;
    case runtime::ExecutionEvent::Type::kTaskStarted:
    case runtime::ExecutionEvent::Type::kTaskCompleted:
    case runtime::ExecutionEvent::Type::kTaskFailed:
    case runtime::ExecutionEvent::Type::kTaskCancelled:
    case runtime::ExecutionEvent::Type::kTaskSkippedByCache:
    case runtime::ExecutionEvent::Type::kTaskSkippedByResume:
    case runtime::ExecutionEvent::Type::kTaskSkippedByControl:
    case runtime::ExecutionEvent::Type::kControlOutcomeRouted:
    case runtime::ExecutionEvent::Type::kGraphTerminalEntered:
        break;
    }

    auto& node = node_record_for(snapshot_, event);
    switch (event.type) {
    case runtime::ExecutionEvent::Type::kTaskStarted:
        node.started = true;
        if (node.started_unix_millis == 0) node.started_unix_millis = timestamp;
        break;
    case runtime::ExecutionEvent::Type::kTaskCompleted:
        if (!node.failed && !node.cancelled) node.completed = true;
        node.finished_unix_millis = timestamp;
        break;
    case runtime::ExecutionEvent::Type::kTaskFailed:
        node.failed = true;
        node.completed = false;
        node.finished_unix_millis = timestamp;
        snapshot_.metadata.outcome = RunOutcome::kFailed;
        break;
    case runtime::ExecutionEvent::Type::kTaskCancelled:
        node.cancelled = true;
        node.completed = false;
        node.finished_unix_millis = timestamp;
        if (!has_failed_fact(snapshot_)) snapshot_.metadata.outcome = RunOutcome::kCancelled;
        break;
    case runtime::ExecutionEvent::Type::kTaskSkippedByCache:
        node.skipped_by_cache = true;
        if (!node.failed && !node.cancelled) node.completed = true;
        node.cache_key = event.message;
        node.finished_unix_millis = timestamp;
        if (!cache_record_exists(snapshot_, node.node_id, node.cache_key)) {
            CacheRecord cache;
            cache.node_id = node.node_id;
            cache.cache_key = node.cache_key;
            cache.outcome = "hit";
            cache.message = event.message;
            cache.timestamp_unix_millis = timestamp;
            snapshot_.cache_records.push_back(std::move(cache));
        }
        break;
    case runtime::ExecutionEvent::Type::kTaskSkippedByResume:
        node.skipped_by_resume = true;
        if (!node.failed && !node.cancelled) node.completed = true;
        node.finished_unix_millis = timestamp;
        node.attributes["resume.skipped"] = "true";
        if (!event.message.empty()) {
            node.attributes["resume.checkpoint_id"] = event.message;
        }
        break;
    case runtime::ExecutionEvent::Type::kTaskSkippedByControl:
        node.skipped_by_control = true;
        if (!node.failed && !node.cancelled) node.completed = true;
        node.finished_unix_millis = timestamp;
        node.attributes["lifecycle.state"] = "skipped_by_control";
        if (!event.message.empty()) node.attributes["control.skip_reason"] = event.message;
        break;
    case runtime::ExecutionEvent::Type::kControlOutcomeRouted:
        node.attributes["control.outcome.id"] = event.outcome_id;
        node.attributes["control.outcome.class"] = event.outcome_class;
        node.attributes["control.outcome.route"] = event.route_kind;
        if (!event.target_node_id.empty()) {
            node.attributes["control.outcome.target_node_id"] = event.target_node_id;
        }
        if (!event.target_pin_id.empty()) {
            node.attributes["control.outcome.target_pin_id"] = event.target_pin_id;
        }
        node.failure_handled = event.failure_handled;
        if (node.failed && node.failure_handled) {
            snapshot_.metadata.outcome = RunOutcome::kCompletedWithRecovery;
        }
        break;
    case runtime::ExecutionEvent::Type::kGraphTerminalEntered:
        node.attributes["control.outcome.route"] = "graph_failed";
        node.attributes["graph.terminal"] = "failed";
        snapshot_.attributes["graph.failed.source_node_id"] = node.node_id;
        snapshot_.attributes["graph.failed.message"] = event.message;
        snapshot_.metadata.outcome = RunOutcome::kFailed;
        break;
    case runtime::ExecutionEvent::Type::kRunStarted:
    case runtime::ExecutionEvent::Type::kRunCompleted:
    case runtime::ExecutionEvent::Type::kRunFailed:
    case runtime::ExecutionEvent::Type::kRunCancelled:
    case runtime::ExecutionEvent::Type::kRunPaused:
        break;
    }
}

void RunSnapshotBuilder::record_diagnostic(const diagnostics::Diagnostic& diagnostic) {
    std::lock_guard<std::mutex> lock(mutex_);
    snapshot_.diagnostics.push_back(diagnostic_record_from(diagnostic));
    if (is_error_or_fatal(diagnostic.severity)) {
        snapshot_.metadata.outcome = RunOutcome::kFailed;
    }
}

void RunSnapshotBuilder::record_diagnostics(const diagnostics::DiagnosticSink& sink) {
    const auto diagnostics = sink.collect_all();
    std::lock_guard<std::mutex> lock(mutex_);
    for (const auto& diagnostic : diagnostics) {
        snapshot_.diagnostics.push_back(diagnostic_record_from(diagnostic));
        if (is_error_or_fatal(diagnostic.severity)) {
            snapshot_.metadata.outcome = RunOutcome::kFailed;
        }
    }
}

RunSnapshot RunSnapshotBuilder::snapshot() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return snapshot_;
}

RunSnapshot RunSnapshotBuilder::finish(RunOutcome forced_outcome) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (forced_outcome != RunOutcome::kUnknown) {
        snapshot_.metadata.outcome = forced_outcome;
    } else {
        snapshot_.metadata.outcome = infer_outcome(snapshot_);
    }
    if (snapshot_.metadata.finished_unix_millis == 0 &&
        snapshot_.metadata.outcome != RunOutcome::kUnknown) {
        snapshot_.metadata.finished_unix_millis = unix_millis({});
    }
    return snapshot_;
}

void to_json(nlohmann::json& j, const RunMetadata& metadata) {
    j = nlohmann::json{
        {"schema_version", metadata.schema_version},
        {"run_id", metadata.run_id},
        {"graph_id", metadata.graph_id},
        {"plan_id", metadata.plan_id},
        {"workflow_name", metadata.workflow_name},
        {"started_unix_millis", metadata.started_unix_millis},
        {"finished_unix_millis", metadata.finished_unix_millis},
        {"outcome", std::string(to_string(metadata.outcome))},
    };
}

void from_json(const nlohmann::json& j, RunMetadata& metadata) {
    if (!j.is_object()) return;
    metadata.schema_version = uint32_or(j, "schema_version", kRunSnapshotSchemaVersion);
    metadata.run_id = string_or(j, "run_id");
    metadata.graph_id = string_or(j, "graph_id");
    metadata.plan_id = string_or(j, "plan_id");
    metadata.workflow_name = string_or(j, "workflow_name");
    metadata.started_unix_millis = int64_or(j, "started_unix_millis");
    metadata.finished_unix_millis = int64_or(j, "finished_unix_millis");
    metadata.outcome = run_outcome_from_string(string_or(j, "outcome", "unknown"));
}

void to_json(nlohmann::json& j, const NodeExecutionRecord& record) {
    j = nlohmann::json{
        {"task_id", record.task_id},
        {"node_id", record.node_id},
        {"manifest_node_id", record.manifest_node_id},
        {"plugin_id", record.plugin_id},
        {"schema_id", record.schema_id},
        {"type_id", record.type_id},
        {"adapter_id", record.adapter_id},
        {"dataset_mapping_id", record.dataset_mapping_id},
        {"node_name", record.node_name},
        {"started", record.started},
        {"completed", record.completed},
        {"failed", record.failed},
        {"failure_handled", record.failure_handled},
        {"cancelled", record.cancelled},
        {"skipped_by_cache", record.skipped_by_cache},
        {"skipped_by_resume", record.skipped_by_resume},
        {"skipped_by_control", record.skipped_by_control},
        {"cache_key", record.cache_key},
        {"message", record.message},
        {"started_unix_millis", record.started_unix_millis},
        {"finished_unix_millis", record.finished_unix_millis},
        {"attributes", record.attributes},
    };
}

void from_json(const nlohmann::json& j, NodeExecutionRecord& record) {
    if (!j.is_object()) return;
    record.task_id = uint64_or(j, "task_id");
    record.node_id = string_or(j, "node_id");
    record.manifest_node_id = string_or(j, "manifest_node_id");
    record.plugin_id = string_or(j, "plugin_id");
    record.schema_id = string_or(j, "schema_id");
    record.type_id = string_or(j, "type_id");
    record.adapter_id = string_or(j, "adapter_id");
    record.dataset_mapping_id = string_or(j, "dataset_mapping_id");
    record.node_name = string_or(j, "node_name");
    record.started = bool_or(j, "started");
    record.completed = bool_or(j, "completed");
    record.failed = bool_or(j, "failed");
    record.failure_handled = bool_or(j, "failure_handled");
    record.cancelled = bool_or(j, "cancelled");
    record.skipped_by_cache = bool_or(j, "skipped_by_cache");
    record.skipped_by_resume = bool_or(j, "skipped_by_resume");
    record.skipped_by_control = bool_or(j, "skipped_by_control");
    record.cache_key = string_or(j, "cache_key");
    record.message = string_or(j, "message");
    record.started_unix_millis = int64_or(j, "started_unix_millis");
    record.finished_unix_millis = int64_or(j, "finished_unix_millis");
    record.attributes = string_map_or(j, "attributes");
}

void to_json(nlohmann::json& j, const DiagnosticRecord& record) {
    j = nlohmann::json{
        {"severity", std::string(diagnostics::to_string(record.severity))},
        {"code", record.code},
        {"message", record.message},
        {"run_id", record.run_id},
        {"node_id", record.node_id},
        {"pin_id", record.pin_id},
        {"field_path", record.field_path},
        {"suggestion", record.suggestion},
        {"asset_id", record.asset_id},
        {"call_site_path", record.call_site_path},
    };
}

void from_json(const nlohmann::json& j, DiagnosticRecord& record) {
    if (!j.is_object()) return;
    record.severity = severity_from_string(string_or(j, "severity", "error"));
    record.code = string_or(j, "code");
    record.message = string_or(j, "message");
    record.run_id = string_or(j, "run_id");
    record.node_id = string_or(j, "node_id");
    record.pin_id = string_or(j, "pin_id");
    record.field_path = string_or(j, "field_path");
    record.suggestion = string_or(j, "suggestion");
    record.asset_id = string_or(j, "asset_id");
    record.call_site_path = string_or(j, "call_site_path");
}

void to_json(nlohmann::json& j, const CacheRecord& record) {
    j = nlohmann::json{
        {"node_id", record.node_id},
        {"cache_key", record.cache_key},
        {"outcome", record.outcome},
        {"message", record.message},
        {"timestamp_unix_millis", record.timestamp_unix_millis},
    };
}

void from_json(const nlohmann::json& j, CacheRecord& record) {
    if (!j.is_object()) return;
    record.node_id = string_or(j, "node_id");
    record.cache_key = string_or(j, "cache_key");
    record.outcome = string_or(j, "outcome");
    record.message = string_or(j, "message");
    record.timestamp_unix_millis = int64_or(j, "timestamp_unix_millis");
}

void to_json(nlohmann::json& j, const EnvironmentSnapshot& environment) {
    j = nlohmann::json{{"values", environment.values}};
}

void from_json(const nlohmann::json& j, EnvironmentSnapshot& environment) {
    if (!j.is_object()) return;
    environment.values = string_map_or(j, "values");
}

void to_json(nlohmann::json& j, const InputDigest& digest) {
    j = nlohmann::json{
        {"id", digest.id},
        {"node_id", digest.node_id},
        {"pin_id", digest.pin_id},
        {"digest", digest.digest},
        {"content_type", digest.content_type},
        {"schema_id", digest.schema_id},
        {"size_bytes", digest.size_bytes},
        {"artifact_uri", digest.artifact_uri},
    };
}

void from_json(const nlohmann::json& j, InputDigest& digest) {
    if (!j.is_object()) return;
    digest.id = string_or(j, "id");
    digest.node_id = string_or(j, "node_id");
    digest.pin_id = string_or(j, "pin_id");
    digest.digest = string_or(j, "digest");
    digest.content_type = string_or(j, "content_type");
    digest.schema_id = string_or(j, "schema_id");
    digest.size_bytes = uint64_or(j, "size_bytes");
    digest.artifact_uri = string_or(j, "artifact_uri");
}

void to_json(nlohmann::json& j, const OutputDigest& digest) {
    j = nlohmann::json{
        {"id", digest.id},
        {"node_id", digest.node_id},
        {"pin_id", digest.pin_id},
        {"digest", digest.digest},
        {"content_type", digest.content_type},
        {"schema_id", digest.schema_id},
        {"size_bytes", digest.size_bytes},
        {"artifact_uri", digest.artifact_uri},
    };
}

void from_json(const nlohmann::json& j, OutputDigest& digest) {
    if (!j.is_object()) return;
    digest.id = string_or(j, "id");
    digest.node_id = string_or(j, "node_id");
    digest.pin_id = string_or(j, "pin_id");
    digest.digest = string_or(j, "digest");
    digest.content_type = string_or(j, "content_type");
    digest.schema_id = string_or(j, "schema_id");
    digest.size_bytes = uint64_or(j, "size_bytes");
    digest.artifact_uri = string_or(j, "artifact_uri");
}

void to_json(nlohmann::json& j, const SimulationSnapshotSummary& summary) {
    j = nlohmann::json{{"state", summary.state},
                       {"processed_events", summary.processed_events},
                       {"emitted_events", summary.emitted_events},
                       {"pending_events", summary.pending_events},
                       {"checkpoint_path", summary.checkpoint_path},
                       {"external_event_log_path", summary.external_event_log_path},
                       {"external_event_log_digest", summary.external_event_log_digest}};
    j["current_time_ns"] = summary.current_time_ns.has_value()
        ? nlohmann::json(*summary.current_time_ns) : nlohmann::json(nullptr);
}

void from_json(const nlohmann::json& j, SimulationSnapshotSummary& summary) {
    if (!j.is_object()) return;
    summary.state = string_or(j, "state");
    summary.processed_events = uint64_or(j, "processed_events");
    summary.emitted_events = uint64_or(j, "emitted_events");
    summary.pending_events = uint64_or(j, "pending_events");
    if (auto it = j.find("current_time_ns"); it != j.end() && it->is_number_integer()) {
        summary.current_time_ns = it->get<std::int64_t>();
    }
    summary.checkpoint_path = string_or(j, "checkpoint_path");
    summary.external_event_log_path = string_or(j, "external_event_log_path");
    summary.external_event_log_digest = string_or(j, "external_event_log_digest");
}

void to_json(nlohmann::json& j, const RunSnapshot& snapshot) {
    j = nlohmann::json{
        {"schema_version", snapshot.metadata.schema_version},
        {"metadata", snapshot.metadata},
        {"environment", snapshot.environment},
        {"nodes", snapshot.nodes},
        {"diagnostics", snapshot.diagnostics},
        {"cache_records", snapshot.cache_records},
        {"inputs", snapshot.inputs},
        {"outputs", snapshot.outputs},
        {"attributes", snapshot.attributes},
    };
    if (snapshot.simulation.has_value()) j["simulation"] = *snapshot.simulation;
}

void from_json(const nlohmann::json& j, RunSnapshot& snapshot) {
    if (!j.is_object()) return;
    if (auto it = j.find("metadata"); it != j.end()) {
        from_json(*it, snapshot.metadata);
    }
    snapshot.metadata.schema_version = uint32_or(
        j, "schema_version", snapshot.metadata.schema_version);
    if (auto it = j.find("environment"); it != j.end()) {
        from_json(*it, snapshot.environment);
    }
    snapshot.nodes = record_array_or<NodeExecutionRecord>(j, "nodes");
    snapshot.diagnostics = record_array_or<DiagnosticRecord>(j, "diagnostics");
    snapshot.cache_records = record_array_or<CacheRecord>(j, "cache_records");
    snapshot.inputs = record_array_or<InputDigest>(j, "inputs");
    snapshot.outputs = record_array_or<OutputDigest>(j, "outputs");
    if (auto it = j.find("simulation"); it != j.end() && it->is_object()) {
        SimulationSnapshotSummary summary;
        from_json(*it, summary);
        snapshot.simulation = std::move(summary);
    } else {
        snapshot.simulation.reset();
    }
    snapshot.attributes = string_map_or(j, "attributes");
}

}  // namespace provenance
}  // namespace openocean
