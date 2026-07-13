/// @file dag_executor.cpp
/// @brief DAGExecutor — 完整 DAG 调度 + 缓存 + 事件链 + 失败传播。
///
/// P0 修复（第三轮审计）：
///   1. thread_pool 从 RunContext 获取（不再本地创建）。
///   2. 执行前检查 cache_store()，命中则 SkippedByCache。
///   3. 每个任务生命周期变更发出 ExecutionEvent（M06 provenance）。
///   4. 失败传播：上游失败 → 递归取消下游。
///   5. 取消分支：pending 任务也计入 result.cancelled。

#include "openocean/runtime/dag_executor.hpp"
#include "openocean/runtime/run_context.hpp"
#include "openocean/runtime/scheduler.hpp"
#include "openocean/artifact/artifact_transport.hpp"
#include "openocean/concurrency/thread_pool.hpp"
#include "openocean/cache/cache_store.hpp"
#include "openocean/cache/fingerprint.hpp"
#include "openocean/diagnostics/diagnostic.hpp"
#include "openocean/base/status.hpp"
#include "openocean/provenance/provenance_writer.hpp"
#include "openocean/runtime/blueprint_language_runtime.hpp"
#include "openocean/debug/watch_capture.hpp"
#include "openocean/versioning/version_lock.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <functional>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <filesystem>
#include <sstream>
#include <string_view>
#include <thread>
#include <tuple>
#include <utility>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace openocean {
namespace runtime {

namespace {

static constexpr std::string_view kRuntimeNodeCacheContentType =
    "application/vnd.openocean.runtime-node-cache.v1";
static constexpr std::uint32_t kRuntimeNodeCacheSchemaVersion = 2;
static constexpr std::array<std::uint8_t, 4> kRuntimeNodeCacheMagic = {'O', 'O', 'N', '1'};
static constexpr std::string_view kRuntimeSnapshotPayloadContentType = "application/octet-stream";
static constexpr std::string_view kRuntimeSnapshotDataRefContentType =
    "application/vnd.openocean.data-ref+json";
using IncomingEdgeMap = std::unordered_map<std::string, std::vector<const compiler::PlanEdge*>>;

enum class AdapterMaterializationMode {
    kSkipAdapters,
    kExecuteAdapters,
};

provenance::RunOutcome outcome_from_result(const ExecutionResult& result) noexcept {
    if (result.failed > 0) return provenance::RunOutcome::kFailed;
    if (result.cancelled > 0) return provenance::RunOutcome::kCancelled;
    if (result.paused > 0) return provenance::RunOutcome::kPaused;
    if (result.all_succeeded) return provenance::RunOutcome::kSucceeded;
    return provenance::RunOutcome::kUnknown;
}

std::string pause_checkpoint_id(const RunContext& ctx, std::string_view plan_id) {
    auto checkpoint_id = ctx.pause_checkpoint_id();
    if (!checkpoint_id.empty()) return checkpoint_id;
    std::string id = ctx.run_id();
    if (!plan_id.empty()) {
        id += ".";
        id += plan_id;
    }
    id += ".pause";
    return id;
}

std::string join_sorted_node_ids(std::vector<std::string> ids) {
    std::sort(ids.begin(), ids.end());
    ids.erase(std::unique(ids.begin(), ids.end()), ids.end());
    std::ostringstream out;
    for (std::size_t i = 0; i < ids.size(); ++i) {
        if (i != 0) out << ",";
        out << ids[i];
    }
    return out.str();
}

std::string payload_digest_hex(const RunContext::DataPayload& payload) {
    cache::FingerprintBuilder builder;
    builder.feed_param("payload.size", static_cast<std::int64_t>(payload.size()));
    if (!payload.empty()) {
        builder.feed_binary_blob(payload.data(), payload.size());
    }
    return builder.finalize().digest.to_hex();
}

std::optional<std::string> artifact_uri_from_data_ref_descriptor(
    const RunContext::DataPayload& payload) {
    if (payload.empty()) return std::nullopt;
    const auto text = std::string(payload.begin(), payload.end());
    const auto parsed = nlohmann::json::parse(text, nullptr, false);
    if (parsed.is_discarded() || !parsed.is_object()) return std::nullopt;
    const auto encoding_it = parsed.find("encoding");
    const auto path_it = parsed.find("path");
    if (encoding_it == parsed.end() || path_it == parsed.end() ||
        !encoding_it->is_string() || !path_it->is_string()) {
        return std::nullopt;
    }
    const auto encoding = encoding_it->get<std::string>();
    if (encoding.empty() || encoding == "json") return std::nullopt;
    const auto path = path_it->get<std::string>();
    if (path.empty()) return std::nullopt;
    return path;
}

std::optional<artifact::ArtifactDescriptor> artifact_descriptor_from_payload(
    const RunContext::DataPayload& payload) {
    if (!artifact::is_artifact_descriptor_payload(payload)) return std::nullopt;
    auto parsed = artifact::artifact_descriptor_from_payload(payload);
    if (parsed.is_error()) return std::nullopt;
    return std::move(parsed).value();
}

void apply_artifact_facts(provenance::InputDigest& digest,
                          const artifact::ArtifactDescriptor& descriptor) {
    digest.digest = descriptor.artifact.digest;
    digest.content_type = std::string(artifact::kArtifactDescriptorContentType);
    digest.schema_id = descriptor.artifact.schema_id;
    digest.size_bytes = descriptor.artifact.size_bytes;
    digest.artifact_uri = descriptor.artifact.artifact_uri;
}

void apply_artifact_facts(provenance::OutputDigest& digest,
                          const artifact::ArtifactDescriptor& descriptor) {
    digest.digest = descriptor.artifact.digest;
    digest.content_type = std::string(artifact::kArtifactDescriptorContentType);
    digest.schema_id = descriptor.artifact.schema_id;
    digest.size_bytes = descriptor.artifact.size_bytes;
    digest.artifact_uri = descriptor.artifact.artifact_uri;
}

void merge_artifact_node_attributes(provenance::NodeExecutionRecord& record,
                                    const artifact::ArtifactDescriptor& descriptor,
                                    std::string_view prefix) {
    auto attributes = artifact::artifact_snapshot_attributes(descriptor, prefix);
    for (auto& [key, value] : attributes) {
        if (!key.empty()) record.attributes[std::move(key)] = std::move(value);
    }
}

provenance::NodeExecutionRecord& node_record_for_plan_node(
    const compiler::ExecutionPlan& plan,
    std::string_view node_id,
    provenance::RunSnapshot& snapshot);

void append_runtime_payload_digests(const compiler::ExecutionPlan& plan,
                                    RunContext& ctx,
                                    provenance::RunSnapshot& snapshot) {
    for (const auto& node : plan.nodes) {
        for (const auto& binding : ctx.data_input_bindings(node.node_id)) {
            if (!ctx.has_data(binding.source_node_id, binding.source_pin_id,
                              binding.schema_id, binding.source_type_id)) {
                continue;
            }
            const auto payload = ctx.get_data(binding.source_node_id, binding.source_pin_id,
                                              binding.schema_id, binding.source_type_id);
            provenance::InputDigest digest;
            digest.id = node.node_id + "." + binding.target_pin_id;
            digest.node_id = node.node_id;
            digest.pin_id = binding.target_pin_id;
            digest.digest = payload_digest_hex(payload);
            digest.content_type = std::string(kRuntimeSnapshotPayloadContentType);
            digest.schema_id = binding.schema_id;
            digest.size_bytes = static_cast<std::uint64_t>(payload.size());
            if (auto descriptor = artifact_descriptor_from_payload(payload);
                descriptor.has_value()) {
                apply_artifact_facts(digest, *descriptor);
                auto& record = node_record_for_plan_node(plan, node.node_id, snapshot);
                merge_artifact_node_attributes(record,
                                               *descriptor,
                                               "artifact.input." + binding.target_pin_id);
            }
            snapshot.inputs.push_back(std::move(digest));
        }

        for (const auto& output : node.outputs) {
            if (!ctx.has_data(node.node_id, output.pin_id, output.schema_id, output.type_id)) {
                continue;
            }
            const auto payload = ctx.get_data(node.node_id, output.pin_id,
                                              output.schema_id, output.type_id);
            provenance::OutputDigest digest;
            digest.id = node.node_id + "." + output.pin_id;
            digest.node_id = node.node_id;
            digest.pin_id = output.pin_id;
            digest.digest = payload_digest_hex(payload);
            digest.content_type = std::string(kRuntimeSnapshotPayloadContentType);
            digest.schema_id = output.schema_id;
            digest.size_bytes = static_cast<std::uint64_t>(payload.size());
            if (auto descriptor = artifact_descriptor_from_payload(payload);
                descriptor.has_value()) {
                apply_artifact_facts(digest, *descriptor);
                auto& record = node_record_for_plan_node(plan, node.node_id, snapshot);
                merge_artifact_node_attributes(record,
                                               *descriptor,
                                               "artifact.output." + output.pin_id);
            } else if (auto artifact_uri = artifact_uri_from_data_ref_descriptor(payload);
                artifact_uri.has_value()) {
                digest.content_type = std::string(kRuntimeSnapshotDataRefContentType);
                digest.artifact_uri = std::move(*artifact_uri);
            }
            snapshot.outputs.push_back(std::move(digest));
        }
    }
}

provenance::NodeExecutionRecord& node_record_for_plan_node(
    const compiler::ExecutionPlan& plan,
    std::string_view node_id,
    provenance::RunSnapshot& snapshot) {
    auto node_it = std::find_if(snapshot.nodes.begin(), snapshot.nodes.end(),
                                [&](const auto& record) {
                                    return record.node_id == node_id;
                                });
    if (node_it == snapshot.nodes.end()) {
        provenance::NodeExecutionRecord record;
        record.node_id = std::string(node_id);
        snapshot.nodes.push_back(std::move(record));
        node_it = std::prev(snapshot.nodes.end());
    }

    if (const auto plan_it = std::find_if(plan.nodes.begin(), plan.nodes.end(),
                                          [&](const auto& node) {
                                              return node.node_id == node_id;
                                          });
        plan_it != plan.nodes.end()) {
        node_it->manifest_node_id = plan_it->manifest_node_id;
        node_it->plugin_id = plan_it->plugin_id;
        node_it->adapter_id = plan_it->adapter_id;
        node_it->dataset_mapping_id = plan_it->dataset_mapping_id;
        if (!plan_it->outputs.empty()) {
            node_it->schema_id = plan_it->outputs.front().schema_id;
            node_it->type_id = plan_it->outputs.front().type_id;
        } else if (!plan_it->inputs.empty()) {
            node_it->schema_id = plan_it->inputs.front().schema_id;
            node_it->type_id = plan_it->inputs.front().type_id;
        }
        auto attrs = versioning::make_version_lock(*plan_it).to_snapshot_attributes("version_lock");
        node_it->attributes.insert(attrs.begin(), attrs.end());
    }
    return *node_it;
}

std::map<std::string, std::string> control_provenance_attributes(
    const blueprint::ControlSpec& control) {
    std::map<std::string, std::string> attributes;
    if (control.empty()) return attributes;

    attributes["control.kind"] = std::string(blueprint::to_string(control.kind));
    attributes["control.version"] = std::to_string(control.version);
    if (control.max_iterations > 0) {
        attributes["control.max_iterations"] = std::to_string(control.max_iterations);
    }
    if (control.max_elapsed_ms > 0) {
        attributes["control.max_elapsed_ms"] = std::to_string(control.max_elapsed_ms);
    }
    if (!control.subworkflow_id.empty()) {
        attributes["control.subworkflow_id"] = control.subworkflow_id;
    }
    if (!control.parameter_pin_id.empty()) {
        attributes["control.parameter_pin_id"] = control.parameter_pin_id;
    }
    if (!control.condition_pin_id.empty()) {
        attributes["control.condition_pin_id"] = control.condition_pin_id;
    }
    if (!control.body_entry_pin_id.empty()) {
        attributes["control.body_entry_pin_id"] = control.body_entry_pin_id;
    }
    for (const auto& [key, value] : control.attributes) {
        if (!key.empty()) attributes["control.attr." + key] = value;
    }
    return attributes;
}

void append_plan_control_attributes(const compiler::ExecutionPlan& plan,
                                    provenance::RunSnapshot& snapshot) {
    for (const auto& node : plan.nodes) {
        auto attributes = control_provenance_attributes(node.control);
        if (attributes.empty()) continue;
        auto& record = node_record_for_plan_node(plan, node.node_id, snapshot);
        for (const auto& [key, value] : attributes) {
            record.attributes[key] = value;
        }
    }
}

void append_node_provenance_attributes(const compiler::ExecutionPlan& plan,
                                       RunContext& ctx,
                                       provenance::RunSnapshot& snapshot) {
    const auto all_attributes = ctx.all_node_provenance_attributes();
    for (const auto& [node_id, attributes] : all_attributes) {
        if (attributes.empty()) continue;
        auto& record = node_record_for_plan_node(plan, node_id, snapshot);
        for (const auto& [key, value] : attributes) {
            if (!key.empty()) record.attributes[key] = value;
        }
    }
}

void append_pause_checkpoint_attributes(const compiler::ExecutionPlan& plan,
                                        const RunContext& ctx,
                                        const ExecutionResult& result,
                                        provenance::RunSnapshot& snapshot) {
    if (result.paused == 0) return;

    std::vector<std::string> completed_nodes;
    completed_nodes.reserve(snapshot.nodes.size());
    for (const auto& record : snapshot.nodes) {
        if (!record.node_id.empty() &&
            (record.completed || record.skipped_by_cache || record.skipped_by_resume)) {
            completed_nodes.push_back(record.node_id);
        }
    }

    std::unordered_set<std::string> completed_set(completed_nodes.begin(), completed_nodes.end());
    std::vector<std::string> pending_nodes;
    pending_nodes.reserve(plan.nodes.size());
    for (const auto& node : plan.nodes) {
        if (completed_set.find(node.node_id) == completed_set.end()) {
            pending_nodes.push_back(node.node_id);
        }
    }

    snapshot.attributes["lifecycle.state"] = "paused";
    snapshot.attributes["lifecycle.pause.reason"] = ctx.pause_reason().empty()
        ? "paused"
        : ctx.pause_reason();
    snapshot.attributes["checkpoint.id"] = pause_checkpoint_id(ctx, plan.id);
    snapshot.attributes["checkpoint.resumable"] = "true";
    snapshot.attributes["checkpoint.completed_count"] = std::to_string(completed_nodes.size());
    snapshot.attributes["checkpoint.pending_count"] = std::to_string(pending_nodes.size());
    snapshot.attributes["checkpoint.completed_nodes"] = join_sorted_node_ids(std::move(completed_nodes));
    snapshot.attributes["checkpoint.pending_nodes"] = join_sorted_node_ids(std::move(pending_nodes));
}

void append_resume_checkpoint_attributes(const RunContext& ctx,
                                         const ExecutionResult& result,
                                         provenance::RunSnapshot& snapshot) {
    const auto checkpoint = ctx.resume_checkpoint();
    if (!checkpoint.has_value()) return;

    snapshot.attributes["resume.enabled"] = "true";
    snapshot.attributes["resume.checkpoint_id"] = checkpoint->checkpoint_id;
    snapshot.attributes["resume.source_run_id"] = checkpoint->source_run_id;
    snapshot.attributes["resume.source_snapshot_path"] = checkpoint->source_snapshot_path;
    snapshot.attributes["resume.skipped_count"] = std::to_string(result.skipped_by_resume);
    snapshot.attributes["resume.completed_nodes"] = join_sorted_node_ids(checkpoint->completed_nodes);
    snapshot.attributes["resume.pending_nodes"] = join_sorted_node_ids(checkpoint->pending_nodes);
}

void append_plan_node_lifecycle_facts(const compiler::ExecutionPlan& plan,
                                      const ExecutionResult& result,
                                      provenance::RunSnapshot& snapshot) {
    for (const auto& node : plan.nodes) {
        auto& record = node_record_for_plan_node(plan, node.node_id, snapshot);
        if (record.completed || record.failed || record.cancelled ||
            record.skipped_by_cache || record.skipped_by_resume) {
            if (record.failed) {
                record.attributes["lifecycle.state"] = "failed";
            } else if (record.cancelled) {
                record.attributes["lifecycle.state"] = "cancelled";
            } else if (record.skipped_by_resume) {
                record.attributes["lifecycle.state"] = "skipped_by_resume";
            } else if (record.skipped_by_cache) {
                record.attributes["lifecycle.state"] = "skipped_by_cache";
            } else {
                record.attributes["lifecycle.state"] = "succeeded";
            }
            continue;
        }

        if (result.paused > 0) {
            record.attributes["lifecycle.state"] = "pending_after_pause";
        } else if (result.cancelled > 0) {
            record.attributes["lifecycle.state"] = "pending_after_cancel";
        } else if (result.failed > 0) {
            record.attributes["lifecycle.state"] = "blocked_after_failure";
        } else {
            record.attributes["lifecycle.state"] = "not_started";
        }
    }
}

void emit_snapshot_write_diagnostic(RunContext& ctx, const Status& status) {
    if (status.ok()) return;
    diagnostics::Diagnostic diagnostic;
    diagnostic.severity = diagnostics::Severity::kWarning;
    diagnostic.code = "OO-RUNTIME-SNAPSHOT-WRITE-001";
    diagnostic.message = status.message();
    diagnostic.run_id = ctx.run_id();
    diagnostic.field_path = status.field_path().empty() ? "run_snapshot_path" : status.field_path();
    diagnostic.suggestion = "Fix the RunSnapshot output path; Runtime result is preserved.";
    ctx.diagnostic_sink().emit(std::move(diagnostic));
}

void emit_trace_write_diagnostic(RunContext& ctx, const Status& status) {
    if (status.ok()) return;
    diagnostics::Diagnostic diagnostic;
    diagnostic.severity = diagnostics::Severity::kError;
    diagnostic.code = "OO-RUNTIME-TRACE-WRITE-001";
    diagnostic.message = status.message();
    diagnostic.run_id = ctx.run_id();
    diagnostic.field_path = "trace_config.output_path";
    diagnostic.suggestion =
        "Fix trace persistence or capacity; audit-critical trace loss is not accepted.";
    ctx.diagnostic_sink().emit(std::move(diagnostic));
}

void record_scheduler_batch_trace(RunContext& ctx,
                                  std::size_t ready_count,
                                  std::size_t pending_count,
                                  int running_count) {
    if (!ctx.trace_enabled()) return;
    trace::TraceEvent event;
    event.channel = trace::TraceChannel::kScheduler;
    event.importance = trace::TraceImportance::kTelemetry;
    event.name = "scheduler.ready_batch";
    event.attributes.emplace("ready_count", std::to_string(ready_count));
    event.attributes.emplace("pending_count", std::to_string(pending_count));
    event.attributes.emplace("running_count", std::to_string(running_count));
    (void)ctx.record_trace_event(std::move(event));
}

class RuntimeSnapshotSession {
public:
    RuntimeSnapshotSession(RunContext& ctx, const compiler::ExecutionPlan& plan)
        : ctx_(ctx)
        , plan_(plan)
        , enabled_(ctx.run_snapshot_enabled()) {
        if (!enabled_) return;

        original_sink_ = ctx_.event_sink();
        builder_ = std::make_unique<provenance::RunSnapshotBuilder>(
            ctx_.run_id(), plan_.graph_id, plan_.id);
        builder_->set_workflow_name(ctx_.workflow_name());
        ctx_.set_event_sink([this](const ExecutionEvent& event) {
            if (builder_) builder_->record_event(event);
            if (original_sink_) original_sink_(event);
        });
    }

    RuntimeSnapshotSession(const RuntimeSnapshotSession&) = delete;
    RuntimeSnapshotSession& operator=(const RuntimeSnapshotSession&) = delete;

    ~RuntimeSnapshotSession() {
        if (enabled_) {
            ctx_.set_event_sink(std::move(original_sink_));
        }
    }

    void write(const ExecutionResult& result) {
        if (!enabled_ || !builder_) return;

        const auto trace_status = ctx_.finalize_trace();
        emit_trace_write_diagnostic(ctx_, trace_status);
        builder_->record_diagnostics(ctx_.diagnostic_sink());
        auto snapshot = builder_->finish(outcome_from_result(result));
        snapshot.metadata.workflow_name = ctx_.workflow_name();
        snapshot.attributes["plan_version"] = std::to_string(plan_.version);
        if (!plan_.language.empty()) {
            snapshot.attributes["language.root_asset_id"] = plan_.language.root_asset_id;
            snapshot.attributes["language.program_digest"] = plan_.language.digest;
            snapshot.attributes["language.callable_count"] =
                std::to_string(plan_.language.callables.size());
            snapshot.attributes["language.interface_binding_count"] =
                std::to_string(plan_.language.interface_bindings.size());
        }
        if (const auto trace = ctx_.trace_summary(); trace.has_value()) {
            snapshot.attributes["trace.format_version"] =
                std::to_string(trace->format_version);
            snapshot.attributes["trace.path"] = trace->output_path.string();
            snapshot.attributes["trace.payload_digest"] = trace->payload_digest;
            snapshot.attributes["trace.event_count"] =
                std::to_string(trace->event_count);
            snapshot.attributes["trace.dropped_telemetry_events"] =
                std::to_string(trace->dropped_telemetry_events);
            snapshot.attributes["trace.rejected_critical_events"] =
                std::to_string(trace->rejected_critical_events);
        } else if (trace_status.is_error()) {
            snapshot.attributes["trace.error"] = trace_status.message();
        }
        if (!plan_.blueprint_digest.empty()) {
            snapshot.attributes["blueprint.format_version"] = "2";
            snapshot.attributes["blueprint.revision"] =
                std::to_string(plan_.blueprint_revision);
            snapshot.attributes["blueprint.execution_digest"] = plan_.blueprint_digest;
            snapshot.attributes["blueprint.content_digest"] =
                plan_.blueprint_authoring_digest.empty()
                    ? plan_.blueprint_digest
                    : plan_.blueprint_authoring_digest;
        }
        auto plan_fingerprint = cache::fingerprint_execution_plan(plan_);
        if (plan_fingerprint.ok()) {
            snapshot.attributes["plan_digest"] = plan_fingerprint.value().to_hex();
        } else {
            const auto status = plan_fingerprint.status();
            snapshot.attributes["plan_digest_error"] = status.message();
        }
        auto lock_attrs = versioning::make_version_locks(plan_).to_snapshot_attributes("version_lock");
        snapshot.attributes.insert(lock_attrs.begin(), lock_attrs.end());
        append_plan_control_attributes(plan_, snapshot);
        append_node_provenance_attributes(plan_, ctx_, snapshot);
        append_runtime_payload_digests(plan_, ctx_, snapshot);
        append_pause_checkpoint_attributes(plan_, ctx_, result, snapshot);
        append_resume_checkpoint_attributes(ctx_, result, snapshot);
        append_plan_node_lifecycle_facts(plan_, result, snapshot);
        for (const auto& plan_node : plan_.nodes) {
            const auto snapshot_node = std::find_if(
                snapshot.nodes.begin(),
                snapshot.nodes.end(),
                [&](const auto& candidate) { return candidate.node_id == plan_node.node_id; });
            if (snapshot_node != snapshot.nodes.end() &&
                !plan_node.configuration_digest.empty()) {
                snapshot_node->attributes["configuration_digest"] =
                    plan_node.configuration_digest;
            }
        }

        provenance::ProvenanceWriter writer;
        auto status = writer.write_json(snapshot, ctx_.run_snapshot_path());
        ctx_.set_last_run_snapshot_status(status);
        emit_snapshot_write_diagnostic(ctx_, status);
    }

private:
    RunContext& ctx_;
    const compiler::ExecutionPlan& plan_;
    bool enabled_ = false;
    RunContext::EventSink original_sink_;
    std::unique_ptr<provenance::RunSnapshotBuilder> builder_;
};

void emit_runtime_diagnostic(RunContext& ctx,
                             std::string code,
                             std::string message,
                             std::string node_id,
                             std::string pin_id,
                             std::string field_path,
                             std::string suggestion) {
    diagnostics::Diagnostic diagnostic;
    diagnostic.severity = diagnostics::Severity::kError;
    diagnostic.code = std::move(code);
    diagnostic.message = std::move(message);
    diagnostic.run_id = ctx.run_id();
    diagnostic.node_id = std::move(node_id);
    diagnostic.pin_id = std::move(pin_id);
    diagnostic.field_path = std::move(field_path);
    diagnostic.suggestion = std::move(suggestion);
    ctx.diagnostic_sink().emit(std::move(diagnostic));
}

void emit_runtime_warning(RunContext& ctx,
                          std::string code,
                          std::string message,
                          std::string node_id,
                          std::string pin_id,
                          std::string field_path,
                          std::string suggestion) {
    diagnostics::Diagnostic diagnostic;
    diagnostic.severity = diagnostics::Severity::kWarning;
    diagnostic.code = std::move(code);
    diagnostic.message = std::move(message);
    diagnostic.run_id = ctx.run_id();
    diagnostic.node_id = std::move(node_id);
    diagnostic.pin_id = std::move(pin_id);
    diagnostic.field_path = std::move(field_path);
    diagnostic.suggestion = std::move(suggestion);
    ctx.diagnostic_sink().emit(std::move(diagnostic));
}

std::string runtime_contract_diagnostic_code(const Status& status) {
    if (status.code() == ErrorCode::kMissingDependency) {
        return "OO-RUNTIME-CONTRACT-003";
    }
    if (status.field_path().find("adapter_output") != std::string::npos) {
        return "OO-RUNTIME-CONTRACT-006";
    }
    if (status.field_path().find("adapters.") != std::string::npos ||
        status.field_path() == "contract_adapter_executor_registry") {
        return "OO-RUNTIME-CONTRACT-004";
    }
    return "OO-RUNTIME-CONTRACT-001";
}

void emit_runtime_contract_diagnostic(RunContext& ctx,
                                      const compiler::PlanNode& node,
                                      const Status& status) {
    emit_runtime_diagnostic(ctx,
                            runtime_contract_diagnostic_code(status),
                            status.message(),
                            status.node_id().empty() ? node.node_id : status.node_id(),
                            status.pin_id(),
                            status.field_path(),
                            status.suggestion());
}

bool has_pin(const compiler::PlanNode& node, const std::string& pin_id) {
    auto matches = [&](const compiler::PlanPinContract& pin) {
        return pin.pin_id == pin_id;
    };
    return std::any_of(node.inputs.begin(), node.inputs.end(), matches)
        || std::any_of(node.outputs.begin(), node.outputs.end(), matches);
}

ExecutionResult reject_plan(RunContext& ctx,
                            const compiler::ExecutionPlan& plan,
                            std::string code,
                            std::string message,
                            std::string node_id = {},
                            std::string pin_id = {},
                            std::string field_path = {},
                            std::string suggestion = {}) {
    ExecutionResult result;
    result.total_tasks = plan.nodes.size();
    result.failed = 1;
    emit_runtime_diagnostic(ctx, std::move(code), std::move(message), std::move(node_id),
                            std::move(pin_id), std::move(field_path), std::move(suggestion));
    return result;
}

void append_u64_le(std::vector<std::uint8_t>& out, std::uint64_t value) {
    for (int i = 0; i < 8; ++i) {
        out.push_back(static_cast<std::uint8_t>((value >> (i * 8)) & 0xFF));
    }
}

bool read_u64_le(const std::vector<std::uint8_t>& bytes,
                 std::size_t& offset,
                 std::uint64_t& value) {
    if (offset > bytes.size() || bytes.size() - offset < 8) return false;
    value = 0;
    for (int i = 0; i < 8; ++i) {
        value |= static_cast<std::uint64_t>(bytes[offset + static_cast<std::size_t>(i)]) << (i * 8);
    }
    offset += 8;
    return true;
}

void append_bytes(std::vector<std::uint8_t>& out, const std::string& text) {
    append_u64_le(out, static_cast<std::uint64_t>(text.size()));
    out.insert(out.end(), text.begin(), text.end());
}

void append_bytes(std::vector<std::uint8_t>& out, const RunContext::DataPayload& data) {
    append_u64_le(out, static_cast<std::uint64_t>(data.size()));
    out.insert(out.end(), data.begin(), data.end());
}

bool read_string(const std::vector<std::uint8_t>& bytes,
                 std::size_t& offset,
                 std::string& value) {
    std::uint64_t size = 0;
    if (!read_u64_le(bytes, offset, size)) return false;
    if (size > bytes.size() - offset) return false;
    value.assign(reinterpret_cast<const char*>(bytes.data() + offset),
                 static_cast<std::size_t>(size));
    offset += static_cast<std::size_t>(size);
    return true;
}

bool read_payload(const std::vector<std::uint8_t>& bytes,
                  std::size_t& offset,
                  RunContext::DataPayload& value) {
    std::uint64_t size = 0;
    if (!read_u64_le(bytes, offset, size)) return false;
    if (size > bytes.size() - offset) return false;
    value.assign(bytes.begin() + static_cast<std::ptrdiff_t>(offset),
                 bytes.begin() + static_cast<std::ptrdiff_t>(offset + static_cast<std::size_t>(size)));
    offset += static_cast<std::size_t>(size);
    return true;
}

std::vector<compiler::PlanPinContract> sorted_pins(std::vector<compiler::PlanPinContract> pins) {
    std::sort(pins.begin(), pins.end(), [](const auto& lhs, const auto& rhs) {
        return lhs.pin_id < rhs.pin_id;
    });
    return pins;
}

std::vector<DataInputBinding> sorted_bindings(std::vector<DataInputBinding> bindings) {
    std::sort(bindings.begin(), bindings.end(), [](const auto& lhs, const auto& rhs) {
        return std::tie(lhs.target_pin_id, lhs.source_node_id, lhs.source_pin_id,
                        lhs.schema_id, lhs.source_type_id, lhs.target_type_id)
             < std::tie(rhs.target_pin_id, rhs.source_node_id, rhs.source_pin_id,
                        rhs.schema_id, rhs.source_type_id, rhs.target_type_id);
    });
    return bindings;
}

void feed_pin_contract(cache::FingerprintBuilder& builder,
                       const std::string& prefix,
                       const compiler::PlanPinContract& pin) {
    builder.feed_param(prefix + ".pin_id", pin.pin_id);
    builder.feed_param(prefix + ".schema_id", pin.schema_id);
    builder.feed_schema_version(prefix + "." + pin.schema_id,
                                static_cast<int>(pin.contract_version));
    builder.feed_param(prefix + ".type_id", pin.type_id);
    builder.feed_param(prefix + ".adapter_id", pin.adapter_id);
    builder.feed_param(prefix + ".dataset_mapping_id", pin.dataset_mapping_id);
}

void feed_runtime_field_binding(cache::FingerprintBuilder& builder,
                                const std::string& prefix,
                                const contracts::FieldBinding& binding) {
    builder.feed_param(prefix + ".target_field", binding.target_field);
    builder.feed_param(prefix + ".source.type", std::string(contracts::to_string(binding.source.type)));
    builder.feed_param(prefix + ".source.node_id", binding.source.node_id);
    builder.feed_param(prefix + ".source.field_path", binding.source.field_path);
    builder.feed_param(prefix + ".source.value", binding.source.value);
    builder.feed_param(prefix + ".source.parameter_name", binding.source.parameter_name);
    builder.feed_param(prefix + ".mapping.count",
                       static_cast<std::int64_t>(binding.mapping.operations.size()));
    for (std::size_t i = 0; i < binding.mapping.operations.size(); ++i) {
        const auto& op = binding.mapping.operations[i];
        const auto op_prefix = prefix + ".mapping." + std::to_string(i);
        builder.feed_param(op_prefix + ".kind", std::string(contracts::to_string(op.kind)));
        builder.feed_param(op_prefix + ".argument", op.argument);
    }
}

void feed_runtime_connection_contract(cache::FingerprintBuilder& builder,
                                      const std::string& prefix,
                                      const compiler::PlanConnectionContract& connection) {
    builder.feed_param(prefix + ".resolution", std::string(compiler::to_string(connection.resolution)));
    builder.feed_param(prefix + ".upstream_schema_id", connection.upstream_schema_id);
    builder.feed_param(prefix + ".upstream_schema_version", connection.upstream_schema_version);
    builder.feed_param(prefix + ".downstream_schema_id", connection.downstream_schema_id);
    builder.feed_param(prefix + ".downstream_schema_version", connection.downstream_schema_version);
    builder.feed_param(prefix + ".adapter_id", connection.adapter_id);
    builder.feed_param(prefix + ".adapter_version", connection.adapter_version);
    builder.feed_param(prefix + ".adapter_lossy", connection.adapter_lossy ? "true" : "false");
    builder.feed_param(prefix + ".adapter_requires_confirmation",
                       connection.adapter_requires_confirmation ? "true" : "false");
    builder.feed_param(prefix + ".field_binding_count",
                       static_cast<std::int64_t>(connection.field_bindings.size()));
    for (std::size_t i = 0; i < connection.field_bindings.size(); ++i) {
        feed_runtime_field_binding(builder,
                                   prefix + ".field_bindings." + std::to_string(i),
                                   connection.field_bindings[i]);
    }
}

Status feed_runtime_payload_cache_facts(cache::FingerprintBuilder& builder,
                                        const std::string& prefix,
                                        const RunContext::DataPayload& payload) {
    if (artifact::is_artifact_descriptor_payload(payload)) {
        auto descriptor = artifact::artifact_descriptor_from_payload(payload);
        if (descriptor.is_error()) return descriptor.status();
        artifact::feed_artifact_cache_facts(builder,
                                            prefix + ".artifact",
                                            descriptor.value());
        return Status::Ok();
    }
    builder.feed_param(prefix + ".payload_size", static_cast<std::int64_t>(payload.size()));
    if (!payload.empty()) builder.feed_binary_blob(payload.data(), payload.size());
    return Status::Ok();
}

Result<cache::CacheKey> build_runtime_node_cache_key(const compiler::ExecutionPlan& plan,
                                                     const compiler::PlanNode& node,
                                                     RunContext& ctx) {
    cache::FingerprintBuilder builder;
    builder.feed_param("runtime_cache.kind", "execution_plan_node_output");
    builder.feed_param("plan.graph_id", plan.graph_id);
    builder.feed_param("plan.version", static_cast<std::int64_t>(plan.version));
    builder.feed_param("plan.blueprint_digest", plan.blueprint_digest);
    builder.feed_param("node.configuration_digest", node.configuration_digest);
    builder.feed_param("node.node_id", node.node_id);
    builder.feed_param("node.manifest_node_id", node.manifest_node_id);
    builder.feed_param("node.plugin_id", node.plugin_id);
    builder.feed_param("node.plugin_version", node.plugin_version);
    builder.feed_param("node.abi_version", node.abi_version);
    builder.feed_schema_version("node.contract." + node.manifest_node_id,
                                static_cast<int>(node.contract_version));
    builder.feed_param("node.adapter_id", node.adapter_id);
    builder.feed_param("node.adapter_version", node.adapter_version);
    builder.feed_param("node.dataset_mapping_id", node.dataset_mapping_id);
    versioning::feed_version_lock(builder, "version_lock.node", versioning::make_version_lock(node));
    builder.feed_param("node.input_mode", node.input_mode);
    builder.feed_param("node.streaming_mode", node.streaming_mode);
    if (!node.control.empty()) {
        builder.feed_param("node.control.kind", std::string(blueprint::to_string(node.control.kind)));
        builder.feed_param("node.control.version", static_cast<std::int64_t>(node.control.version));
        builder.feed_param("node.control.max_iterations",
                           static_cast<std::int64_t>(node.control.max_iterations));
        builder.feed_param("node.control.max_elapsed_ms",
                           static_cast<std::int64_t>(node.control.max_elapsed_ms));
        builder.feed_param("node.control.subworkflow_id", node.control.subworkflow_id);
        builder.feed_param("node.control.parameter_pin_id", node.control.parameter_pin_id);
        builder.feed_param("node.control.condition_pin_id", node.control.condition_pin_id);
        builder.feed_param("node.control.body_entry_pin_id", node.control.body_entry_pin_id);
        for (const auto& [key, value] : node.control.attributes) {
            builder.feed_param("node.control.attr." + key, value);
        }
    }

    for (const auto& pin : sorted_pins(node.inputs)) {
        feed_pin_contract(builder, "inputs." + pin.pin_id, pin);
    }
    for (const auto& pin : sorted_pins(node.outputs)) {
        feed_pin_contract(builder, "outputs." + pin.pin_id, pin);
    }

    auto bindings = sorted_bindings(ctx.data_input_bindings(node.node_id));
    for (std::size_t index = 0; index < bindings.size(); ++index) {
        const auto& binding = bindings[index];
        const auto prefix = "bindings." + std::to_string(index);
        builder.feed_param(prefix + ".target_pin_id", binding.target_pin_id);
        builder.feed_param(prefix + ".source_node_id", binding.source_node_id);
        builder.feed_param(prefix + ".source_pin_id", binding.source_pin_id);
        builder.feed_param(prefix + ".schema_id", binding.schema_id);
        builder.feed_param(prefix + ".source_type_id", binding.source_type_id);
        builder.feed_param(prefix + ".target_type_id", binding.target_type_id);
        if (!ctx.has_data(binding.source_node_id, binding.source_pin_id,
                          binding.schema_id, binding.source_type_id)) {
            return Result<cache::CacheKey>::Error(Status::Error(
                ErrorCode::kMissingDependency,
                "Cannot build cache key before upstream payload is available",
                "runtime",
                node.node_id,
                binding.target_pin_id,
                "cache.inputs." + binding.source_node_id + "." + binding.source_pin_id,
                "Execute or restore upstream nodes before evaluating cache for this node."));
        }
        auto payload = ctx.get_data(binding.source_node_id, binding.source_pin_id,
                                    binding.schema_id, binding.source_type_id);
        auto payload_status = feed_runtime_payload_cache_facts(builder, prefix, payload);
        if (!payload_status.ok()) {
            return Result<cache::CacheKey>::Error(payload_status);
        }
    }

    for (const auto& edge : plan.edges) {
        if (edge.to_node_id != node.node_id || edge.kind != blueprint::EdgeKind::kData) continue;
        if (edge.connection.resolution == compiler::PlanConnectionResolution::kUnknown) continue;
        feed_runtime_connection_contract(builder,
                                         "connections." + edge.edge_id,
                                         edge.connection);
    }

    auto fingerprint = builder.finalize_checked();
    if (fingerprint.is_error()) return Result<cache::CacheKey>::Error(fingerprint.status());

    auto version = node.plugin_id;
    if (!version.empty()) version += "@";
    version += std::to_string(node.contract_version);
    return Result<cache::CacheKey>::Ok(cache::CacheKey{
        fingerprint.value().digest,
        node.node_id,
        std::move(version),
    });
}

Result<cache::CacheEntry> build_runtime_node_cache_entry(const compiler::PlanNode& node,
                                                         RunContext& ctx) {
    if (node.outputs.empty()) {
        return Result<cache::CacheEntry>::Error(Status::Error(
            ErrorCode::kCacheError,
            "Node has no declared outputs to cache",
            "runtime",
            node.node_id,
            {},
            "nodes." + node.node_id + ".outputs",
            "Only nodes with declared output contracts are written to runtime cache."));
    }

    std::vector<std::uint8_t> bytes;
    bytes.insert(bytes.end(), kRuntimeNodeCacheMagic.begin(), kRuntimeNodeCacheMagic.end());
    const auto outputs = sorted_pins(node.outputs);
    append_u64_le(bytes, static_cast<std::uint64_t>(outputs.size()));
    for (const auto& output : outputs) {
        if (!ctx.has_data(node.node_id, output.pin_id, output.schema_id, output.type_id)) {
            return Result<cache::CacheEntry>::Error(Status::Error(
                ErrorCode::kCacheError,
                "Node executor succeeded but did not publish a declared output",
                "runtime",
                node.node_id,
                output.pin_id,
                "nodes." + node.node_id + ".outputs." + output.pin_id,
                "Publish every declared output before the executor returns success."));
        }
        const auto payload = ctx.get_data(node.node_id, output.pin_id, output.schema_id, output.type_id);
        append_bytes(bytes, output.pin_id);
        append_bytes(bytes, output.schema_id);
        append_u64_le(bytes, static_cast<std::uint64_t>(output.contract_version));
        append_bytes(bytes, output.type_id);
        append_bytes(bytes, payload);
    }

    const auto attributes = ctx.node_provenance_attributes(node.node_id);
    append_u64_le(bytes, static_cast<std::uint64_t>(attributes.size()));
    for (const auto& [key, value] : attributes) {
        append_bytes(bytes, key);
        append_bytes(bytes, value);
    }

    cache::CacheEntry entry;
    entry.data = std::move(bytes);
    entry.content_type = std::string(kRuntimeNodeCacheContentType);
    entry.producer = "runtime:" + node.manifest_node_id + ":" + node.node_id;
    entry.schema_version = kRuntimeNodeCacheSchemaVersion;
    return Result<cache::CacheEntry>::Ok(std::move(entry));
}

Status restore_runtime_node_cache_entry(const compiler::PlanNode& node,
                                        const cache::CacheEntry& entry,
                                        RunContext& ctx) {
    if (entry.content_type != kRuntimeNodeCacheContentType) {
        return Status::Error(ErrorCode::kCacheCorrupt,
                             "Runtime node cache content_type mismatch",
                             "runtime",
                             node.node_id,
                             {},
                             "cache.content_type",
                             "Discard this entry and recompute the node.");
    }
    if (entry.schema_version != 1U && entry.schema_version != kRuntimeNodeCacheSchemaVersion) {
        return Status::Error(ErrorCode::kCacheCorrupt,
                             "Runtime node cache schema_version mismatch",
                             "runtime",
                             node.node_id,
                             {},
                             "cache.schema_version",
                             "Discard this entry and rebuild it with the current runtime cache schema.");
    }
    if (entry.data.size() < kRuntimeNodeCacheMagic.size() ||
        !std::equal(kRuntimeNodeCacheMagic.begin(), kRuntimeNodeCacheMagic.end(), entry.data.begin())) {
        return Status::Error(ErrorCode::kCacheCorrupt,
                             "Runtime node cache payload magic mismatch",
                             "runtime",
                             node.node_id,
                             {},
                             "cache.data.magic",
                             "Discard this entry and recompute the node.");
    }

    std::size_t offset = kRuntimeNodeCacheMagic.size();
    std::uint64_t output_count = 0;
    if (!read_u64_le(entry.data, offset, output_count)) {
        return Status::Error(ErrorCode::kCacheCorrupt,
                             "Runtime node cache payload is truncated",
                             "runtime",
                             node.node_id,
                             {},
                             "cache.data.output_count",
                             "Discard this entry and recompute the node.");
    }
    if (output_count != node.outputs.size()) {
        return Status::Error(ErrorCode::kCacheCorrupt,
                             "Runtime node cache output count does not match node contract",
                             "runtime",
                             node.node_id,
                             {},
                             "cache.data.output_count",
                             "Discard this entry and recompute the node.");
    }

    std::unordered_map<std::string, compiler::PlanPinContract> outputs;
    outputs.reserve(node.outputs.size());
    for (const auto& output : node.outputs) outputs.emplace(output.pin_id, output);

    std::unordered_set<std::string> seen;
    std::vector<std::tuple<std::string, std::string, std::string, RunContext::DataPayload>> restored;
    restored.reserve(node.outputs.size());
    for (std::uint64_t index = 0; index < output_count; ++index) {
        std::string pin_id;
        std::string schema_id;
        std::string type_id;
        std::uint64_t contract_version = 0;
        RunContext::DataPayload payload;
        if (!read_string(entry.data, offset, pin_id) ||
            !read_string(entry.data, offset, schema_id) ||
            !read_u64_le(entry.data, offset, contract_version) ||
            !read_string(entry.data, offset, type_id) ||
            !read_payload(entry.data, offset, payload)) {
            return Status::Error(ErrorCode::kCacheCorrupt,
                                 "Runtime node cache output record is truncated",
                                 "runtime",
                                 node.node_id,
                                 pin_id,
                                 "cache.data.outputs",
                                 "Discard this entry and recompute the node.");
        }
        const auto it = outputs.find(pin_id);
        if (it == outputs.end() || !seen.insert(pin_id).second ||
            it->second.schema_id != schema_id ||
            it->second.type_id != type_id ||
            it->second.contract_version != contract_version) {
            return Status::Error(ErrorCode::kCacheCorrupt,
                                 "Runtime node cache output contract does not match current node",
                                 "runtime",
                                 node.node_id,
                                 pin_id,
                                 "cache.data.outputs." + pin_id,
                                 "Discard this entry and recompute the node.");
        }
        restored.emplace_back(std::move(pin_id), std::move(schema_id),
                              std::move(type_id), std::move(payload));
    }
    std::map<std::string, std::string> provenance_attributes;
    if (entry.schema_version >= 2U) {
        std::uint64_t attribute_count = 0;
        if (!read_u64_le(entry.data, offset, attribute_count)) {
            return Status::Error(ErrorCode::kCacheCorrupt,
                                 "Runtime node cache provenance attributes are truncated",
                                 "runtime",
                                 node.node_id,
                                 {},
                                 "cache.data.attributes",
                                 "Discard this entry and recompute the node.");
        }
        for (std::uint64_t index = 0; index < attribute_count; ++index) {
            std::string key;
            std::string value;
            if (!read_string(entry.data, offset, key) ||
                !read_string(entry.data, offset, value) ||
                key.empty()) {
                return Status::Error(ErrorCode::kCacheCorrupt,
                                     "Runtime node cache provenance attribute is invalid",
                                     "runtime",
                                     node.node_id,
                                     {},
                                     "cache.data.attributes",
                                     "Discard this entry and recompute the node.");
            }
            provenance_attributes[std::move(key)] = std::move(value);
        }
    }
    if (offset != entry.data.size()) {
        return Status::Error(ErrorCode::kCacheCorrupt,
                             "Runtime node cache payload has trailing bytes",
                             "runtime",
                             node.node_id,
                             {},
                             "cache.data",
                             "Discard this entry and recompute the node.");
    }

    for (auto& [pin_id, schema_id, type_id, payload] : restored) {
        ctx.put_data(node.node_id, pin_id, schema_id, type_id, std::move(payload));
    }
    ctx.merge_node_provenance_attributes(node.node_id, std::move(provenance_attributes));
    return Status::Ok();
}

[[nodiscard]] bool has_prefix(std::string_view value, std::string_view prefix) noexcept {
    return value.size() >= prefix.size()
        && value.substr(0, prefix.size()) == prefix;
}

[[nodiscard]] std::map<std::string, std::map<std::string, std::string>>
inherited_control_provenance_attributes(RunContext& ctx) {
    std::map<std::string, std::map<std::string, std::string>> inherited;
    for (const auto& [node_id, attributes] : ctx.all_node_provenance_attributes()) {
        std::map<std::string, std::string> filtered;
        for (const auto& [key, value] : attributes) {
            if (has_prefix(key, "control.")) filtered[key] = value;
        }
        if (!filtered.empty()) inherited[node_id] = std::move(filtered);
    }
    return inherited;
}

[[nodiscard]] bool has_runtime_control_options_for_node(
    const compiler::PlanNode& node,
    const ControlRuntimeOptions* options) noexcept {
    if (options == nullptr) return false;
    return options->foreach_values_by_node_id.find(node.node_id)
            != options->foreach_values_by_node_id.end()
        || options->if_conditions_by_node_id.find(node.node_id)
            != options->if_conditions_by_node_id.end()
        || options->if_then_plans_by_node_id.find(node.node_id)
            != options->if_then_plans_by_node_id.end()
        || options->if_else_plans_by_node_id.find(node.node_id)
            != options->if_else_plans_by_node_id.end()
        || options->while_predicates_by_node_id.find(node.node_id)
            != options->while_predicates_by_node_id.end()
        || options->body_plans_by_node_id.find(node.node_id)
            != options->body_plans_by_node_id.end()
        || options->subworkflow_plans_by_node_id.find(node.node_id)
            != options->subworkflow_plans_by_node_id.end();
}

[[nodiscard]] bool is_control_manifest_for_kind(
    const compiler::PlanNode& node,
    blueprint::ControlNodeKind kind) noexcept {
    switch (kind) {
        case blueprint::ControlNodeKind::kIf:
            return node.manifest_node_id == "ControlIf";
        case blueprint::ControlNodeKind::kForEach:
            return node.manifest_node_id == "ControlForEach";
        case blueprint::ControlNodeKind::kWhile:
            return node.manifest_node_id == "ControlWhile";
        case blueprint::ControlNodeKind::kSubWorkflow:
            return node.manifest_node_id == "ControlSubWorkflow";
        case blueprint::ControlNodeKind::kOptimizer:
            return node.manifest_node_id == "ControlOptimizer";
        case blueprint::ControlNodeKind::kNone:
        case blueprint::ControlNodeKind::kUnknown:
            return false;
    }
    return false;
}

[[nodiscard]] bool is_runtime_control_node(const compiler::PlanNode& node,
                                           const ControlRuntimeOptions* options) noexcept {
    switch (node.control.kind) {
        case blueprint::ControlNodeKind::kIf:
        case blueprint::ControlNodeKind::kForEach:
        case blueprint::ControlNodeKind::kWhile:
        case blueprint::ControlNodeKind::kSubWorkflow:
        case blueprint::ControlNodeKind::kOptimizer:
            return is_control_manifest_for_kind(node, node.control.kind)
                || has_runtime_control_options_for_node(node, options);
        case blueprint::ControlNodeKind::kNone:
        case blueprint::ControlNodeKind::kUnknown:
            return false;
    }
    return false;
}

[[nodiscard]] std::string control_run_status_to_string(control::ControlRunStatus status) {
    switch (status) {
        case control::ControlRunStatus::kRunning: return "running";
        case control::ControlRunStatus::kCompleted: return "completed";
        case control::ControlRunStatus::kStopped: return "stopped";
        case control::ControlRunStatus::kCancelled: return "cancelled";
        case control::ControlRunStatus::kPaused: return "paused";
        case control::ControlRunStatus::kFailed: return "failed";
    }
    return "unknown";
}

[[nodiscard]] Status runtime_control_status(ErrorCode code,
                                            std::string message,
                                            std::string node_id,
                                            std::string field_path,
                                            std::string suggestion) {
    return Status::Error(code,
                         std::move(message),
                         "runtime.control",
                         std::move(node_id),
                         {},
                         std::move(field_path),
                         std::move(suggestion));
}

[[nodiscard]] Status emit_control_error(RunContext& ctx,
                                        std::string code,
                                        ErrorCode error_code,
                                        std::string message,
                                        std::string node_id,
                                        std::string field_path,
                                        std::string suggestion) {
    emit_runtime_diagnostic(ctx,
                            std::move(code),
                            message,
                            node_id,
                            {},
                            field_path,
                            suggestion);
    return runtime_control_status(error_code,
                                  std::move(message),
                                  std::move(node_id),
                                  std::move(field_path),
                                  std::move(suggestion));
}

[[nodiscard]] control::ControlRunOptions control_run_options_from_spec(
    const blueprint::ControlSpec& spec,
    RunContext& ctx) {
    control::ControlRunOptions options;
    if (spec.max_iterations > 0) {
        options.max_iterations = spec.max_iterations;
    }
    if (spec.max_elapsed_ms > 0) {
        options.max_elapsed = std::chrono::milliseconds(spec.max_elapsed_ms);
    }
    options.cancellation = ctx.cancellation_token();
    options.pause = ctx.pause_token();
    return options;
}

[[nodiscard]] std::map<std::string, std::string> runtime_control_attributes(
    const control::IterationState& state) {
    std::map<std::string, std::string> attributes;
    attributes["control.runtime.status"] = control_run_status_to_string(state.status());
    attributes["control.stop_reason"] = state.stop_reason();
    attributes["control.iteration.count"] = std::to_string(state.iterations());
    attributes["control.elapsed_ms"] = std::to_string(state.elapsed().count());
    for (const auto& [key, value] : state.attributes()) {
        if (!key.empty()) attributes["control.state." + key] = value;
    }
    return attributes;
}

void merge_runtime_control_attributes(RunContext& ctx,
                                      const std::string& node_id,
                                      const control::IterationState& state) {
    ctx.merge_node_provenance_attributes(node_id, runtime_control_attributes(state));
}

[[nodiscard]] std::map<std::string, std::string> iteration_child_attributes(
    const std::string& control_node_id,
    std::size_t iteration_index,
    const control::ControlValue& value) {
    std::map<std::string, std::string> attributes;
    attributes["control.parent_node_id"] = control_node_id;
    attributes["control.iteration.index"] = std::to_string(iteration_index);
    attributes["control.iteration.value"] = value.describe();
    return attributes;
}

[[nodiscard]] compiler::ExecutionPlan child_plan_for_iteration(
    const compiler::ExecutionPlan& plan,
    const std::string& control_node_id,
    std::size_t iteration_index,
    const std::string& value_description) {
    auto child_plan = plan;
    const auto suffix = ".control." + control_node_id + ".iter."
        + std::to_string(iteration_index);
    child_plan.id += suffix;
    child_plan.graph_id += ".control." + control_node_id;
    for (auto& node : child_plan.nodes) {
        const auto control_scope = "control_parent=" + control_node_id
            + ";iteration=" + std::to_string(iteration_index)
            + ";value=" + value_description;
        if (!node.adapter_id.empty()) node.adapter_id += "|";
        node.adapter_id += control_scope;
    }
    return child_plan;
}

[[nodiscard]] compiler::ExecutionPlan child_plan_for_subworkflow(
    const compiler::ExecutionPlan& plan,
    const std::string& control_node_id) {
    auto child_plan = plan;
    child_plan.id += ".control." + control_node_id + ".subworkflow";
    child_plan.graph_id += ".control." + control_node_id;
    for (auto& node : child_plan.nodes) {
        if (!node.adapter_id.empty()) node.adapter_id += "|";
        node.adapter_id += "control_parent=" + control_node_id + ";subworkflow=true";
    }
    return child_plan;
}

[[nodiscard]] compiler::ExecutionPlan child_plan_for_if_branch(
    const compiler::ExecutionPlan& plan,
    const std::string& control_node_id,
    std::string_view branch_name) {
    auto child_plan = plan;
    child_plan.id += ".control." + control_node_id + ".if." + std::string(branch_name);
    child_plan.graph_id += ".control." + control_node_id;
    for (auto& node : child_plan.nodes) {
        if (!node.adapter_id.empty()) node.adapter_id += "|";
        node.adapter_id += "control_parent=" + control_node_id
            + ";branch=" + std::string(branch_name);
    }
    return child_plan;
}

void merge_child_diagnostics(RunContext& parent_ctx, RunContext& child_ctx) {
    for (auto diagnostic : child_ctx.diagnostic_sink().collect_all()) {
        if (diagnostic.run_id.empty()) diagnostic.run_id = parent_ctx.run_id();
        parent_ctx.diagnostic_sink().emit(std::move(diagnostic));
    }
}

[[nodiscard]] Status execute_child_control_plan(
    const compiler::ExecutionPlan& child_plan,
    RunContext& parent_ctx,
    const NodeExecutorRegistry* registry,
    const ControlRuntimeOptions* control_options,
    const std::string& control_node_id,
    const std::map<std::string, std::string>& inherited_attributes,
    std::string field_path) {
    RunContext child_ctx(parent_ctx.run_id(), parent_ctx.workflow_name());
    child_ctx.set_thread_pool(parent_ctx.thread_pool());
    child_ctx.set_cache_store(parent_ctx.cache_store());
    child_ctx.merge_node_provenance_attributes(control_node_id, inherited_attributes);
    child_ctx.set_event_sink([&parent_ctx](const ExecutionEvent& event) {
        parent_ctx.emit_event(event);
    });

    DAGExecutor child_executor;
    child_executor.set_node_executor_registry(registry);
    child_executor.set_control_runtime_options(control_options);
    const auto child_result = child_executor.execute(child_plan, child_ctx);
    merge_child_diagnostics(parent_ctx, child_ctx);

    if (child_ctx.cancellation_token().is_cancelled() || child_result.cancelled > 0) {
        parent_ctx.request_cancel();
        return runtime_control_status(ErrorCode::kCancelled,
                                      "control child plan requested cancellation",
                                      control_node_id,
                                      std::move(field_path),
                                      "Stop the current control node and propagate cancellation.");
    }
    if (child_result.failed > 0) {
        std::ostringstream message;
        message << "control child plan failed: " << child_plan.id
                << " (failed=" << child_result.failed
                << ", cancelled=" << child_result.cancelled << ")";
        return runtime_control_status(ErrorCode::kTaskFailed,
                                      message.str(),
                                      control_node_id,
                                      std::move(field_path),
                                      "Inspect child plan diagnostics and executor contracts.");
    }
    if (child_ctx.pause_requested() || child_result.paused > 0) {
        parent_ctx.request_pause(child_ctx.pause_reason());
        return Status::Ok();
    }
    if (!child_result.all_succeeded) {
        std::ostringstream message;
        message << "control child plan failed: " << child_plan.id
                << " (failed=" << child_result.failed
                << ", cancelled=" << child_result.cancelled << ")";
        return runtime_control_status(ErrorCode::kTaskFailed,
                                      message.str(),
                                      control_node_id,
                                      std::move(field_path),
                                      "Inspect child plan diagnostics and executor contracts.");
    }
    return Status::Ok();
}

[[nodiscard]] const compiler::ExecutionPlan* find_body_plan(
    const ControlRuntimeOptions& options,
    const std::string& node_id) noexcept {
    const auto it = options.body_plans_by_node_id.find(node_id);
    return it == options.body_plans_by_node_id.end() ? nullptr : &it->second;
}

[[nodiscard]] const compiler::ExecutionPlan* find_subworkflow_plan(
    const ControlRuntimeOptions& options,
    const std::string& node_id) noexcept {
    const auto it = options.subworkflow_plans_by_node_id.find(node_id);
    return it == options.subworkflow_plans_by_node_id.end() ? nullptr : &it->second;
}

[[nodiscard]] const compiler::ExecutionPlan* find_if_branch_plan(
    const ControlRuntimeOptions& options,
    const std::string& node_id,
    bool condition) noexcept {
    const auto& plans = condition
        ? options.if_then_plans_by_node_id
        : options.if_else_plans_by_node_id;
    const auto it = plans.find(node_id);
    return it == plans.end() ? nullptr : &it->second;
}

[[nodiscard]] Status execute_if_control_node(
    const compiler::PlanNode& node,
    RunContext& ctx,
    const NodeExecutorRegistry* registry,
    const ControlRuntimeOptions& options) {
    const auto condition_it = options.if_conditions_by_node_id.find(node.node_id);
    if (condition_it == options.if_conditions_by_node_id.end()) {
        return emit_control_error(ctx,
                                  "OO-RUNTIME-CONTROL-009",
                                  ErrorCode::kInvalidArgument,
                                  "If control node has no condition",
                                  node.node_id,
                                  "control.condition",
                                  "Bind a deterministic condition before executing this If control node.");
    }

    const bool condition = condition_it->second;
    const auto branch_name = condition ? std::string("then") : std::string("else");
    const auto branch_plan = find_if_branch_plan(options, node.node_id, condition);
    if (branch_plan == nullptr) {
        return emit_control_error(ctx,
                                  "OO-RUNTIME-CONTROL-010",
                                  ErrorCode::kInvalidArgument,
                                  "If control node has no selected branch plan",
                                  node.node_id,
                                  condition ? "control.then_plan" : "control.else_plan",
                                  "Attach a compiled ExecutionPlan for the selected If branch.");
    }

    control::IterationState state(node.node_id);
    state.set_attribute("branch_selected", branch_name);
    state.set_attribute("branch_plan_id", branch_plan->id);

    std::map<std::string, std::string> inherited;
    inherited["control.parent_node_id"] = node.node_id;
    inherited["control.branch.selected"] = branch_name;
    inherited["control.branch.plan_id"] = branch_plan->id;
    inherited["control.condition.value"] = condition ? "true" : "false";

    auto child_plan = child_plan_for_if_branch(*branch_plan, node.node_id, branch_name);
    auto child_status = execute_child_control_plan(child_plan,
                                                   ctx,
                                                   registry,
                                                   &options,
                                                   node.node_id,
                                                   inherited,
                                                   condition ? "control.then_plan" : "control.else_plan");
    if (!child_status.ok()) {
        if (child_status.code() == ErrorCode::kCancelled) {
            state.mark_cancelled();
            auto attributes = runtime_control_attributes(state);
            attributes["control.branch.selected"] = branch_name;
            attributes["control.branch.plan_id"] = branch_plan->id;
            attributes["control.condition.value"] = condition ? "true" : "false";
            ctx.merge_node_provenance_attributes(node.node_id, std::move(attributes));
            return child_status;
        }
        state.mark_failed();
        auto attributes = runtime_control_attributes(state);
        attributes["control.branch.selected"] = branch_name;
        attributes["control.branch.plan_id"] = branch_plan->id;
        attributes["control.condition.value"] = condition ? "true" : "false";
        ctx.merge_node_provenance_attributes(node.node_id, std::move(attributes));
        return emit_control_error(ctx,
                                  "OO-RUNTIME-CONTROL-006",
                                  child_status.code(),
                                  child_status.message(),
                                  node.node_id,
                                  child_status.field_path(),
                                  child_status.suggestion());
    }

    state.record_iteration();
    state.mark_completed();
    auto attributes = runtime_control_attributes(state);
    attributes["control.branch.selected"] = branch_name;
    attributes["control.branch.plan_id"] = branch_plan->id;
    attributes["control.condition.value"] = condition ? "true" : "false";
    ctx.merge_node_provenance_attributes(node.node_id, std::move(attributes));
    return Status::Ok();
}

[[nodiscard]] Status execute_foreach_control_node(
    const compiler::PlanNode& node,
    RunContext& ctx,
    const NodeExecutorRegistry* registry,
    const ControlRuntimeOptions& options) {
    const auto body_plan = find_body_plan(options, node.node_id);
    if (body_plan == nullptr) {
        return emit_control_error(ctx,
                                  "OO-RUNTIME-CONTROL-002",
                                  ErrorCode::kInvalidArgument,
                                  "ForEach control node has no compiled body plan",
                                  node.node_id,
                                  "control.body_plan",
                                  "Attach a compiled body ExecutionPlan for this control node.");
    }

    const auto values_it = options.foreach_values_by_node_id.find(node.node_id);
    const auto values = values_it == options.foreach_values_by_node_id.end()
        ? ControlRuntimeOptions::ControlValues{}
        : values_it->second;

    auto run_options = control_run_options_from_spec(node.control, ctx);
    control::StopCondition stop(run_options);
    auto stop_status = stop.validate(node.node_id);
    if (!stop_status.ok()) {
        return emit_control_error(ctx,
                                  "OO-RUNTIME-CONTROL-007",
                                  stop_status.code(),
                                  stop_status.message(),
                                  node.node_id,
                                  stop_status.field_path(),
                                  stop_status.suggestion());
    }

    control::IterationState state(node.node_id);
    if (values.empty()) {
        state.mark_completed(std::string(control::kStopReasonInputExhausted));
        merge_runtime_control_attributes(ctx, node.node_id, state);
        return Status::Ok();
    }

    for (std::size_t index = 0; index < values.size(); ++index) {
        const auto decision = stop.evaluate(state);
        if (decision.should_stop) {
            if (decision.status == control::ControlRunStatus::kCancelled) {
                state.mark_cancelled();
                merge_runtime_control_attributes(ctx, node.node_id, state);
                return runtime_control_status(ErrorCode::kCancelled,
                                              "ForEach control node was cancelled",
                                              node.node_id,
                                              "control.cancellation",
                                              "Runtime cancellation was requested.");
            }
            if (decision.status == control::ControlRunStatus::kPaused) {
                state.mark_paused(decision.reason);
                merge_runtime_control_attributes(ctx, node.node_id, state);
                return Status::Ok();
            }
            state.mark_stopped(decision.reason);
            merge_runtime_control_attributes(ctx, node.node_id, state);
            return Status::Ok();
        }

        const auto value_description = values[index].describe();
        state.set_attribute("last_index", std::to_string(index));
        state.set_attribute("last_value", value_description);
        auto inherited = iteration_child_attributes(node.node_id, index, values[index]);
        auto child_plan = child_plan_for_iteration(*body_plan, node.node_id, index, value_description);
        auto child_status = execute_child_control_plan(child_plan,
                                                       ctx,
                                                       registry,
                                                       &options,
                                                       node.node_id,
                                                       inherited,
                                                       "control.body_plan");
        if (!child_status.ok()) {
            if (child_status.code() == ErrorCode::kCancelled) {
                state.mark_cancelled();
                merge_runtime_control_attributes(ctx, node.node_id, state);
                return child_status;
            }
            state.mark_failed();
            merge_runtime_control_attributes(ctx, node.node_id, state);
            return emit_control_error(ctx,
                                      "OO-RUNTIME-CONTROL-006",
                                      child_status.code(),
                                      child_status.message(),
                                      node.node_id,
                                      child_status.field_path(),
                                      child_status.suggestion());
        }
        ctx.set_node_provenance_attribute(node.node_id,
                                          "control.iteration." + std::to_string(index) + ".value",
                                          value_description);
        state.record_iteration();
    }

    const auto final_decision = stop.evaluate(state);
    if (final_decision.should_stop && final_decision.status == control::ControlRunStatus::kCancelled) {
        state.mark_cancelled();
        merge_runtime_control_attributes(ctx, node.node_id, state);
        return runtime_control_status(ErrorCode::kCancelled,
                                      "ForEach control node was cancelled",
                                      node.node_id,
                                      "control.cancellation",
                                      "Runtime cancellation was requested.");
    }
    if (final_decision.should_stop && final_decision.status == control::ControlRunStatus::kPaused) {
        state.mark_paused(final_decision.reason);
        merge_runtime_control_attributes(ctx, node.node_id, state);
        return Status::Ok();
    }
    state.mark_completed(std::string(control::kStopReasonInputExhausted));
    merge_runtime_control_attributes(ctx, node.node_id, state);
    return Status::Ok();
}

[[nodiscard]] Status execute_while_control_node(
    const compiler::PlanNode& node,
    RunContext& ctx,
    const NodeExecutorRegistry* registry,
    const ControlRuntimeOptions& options) {
    const auto body_plan = find_body_plan(options, node.node_id);
    if (body_plan == nullptr) {
        return emit_control_error(ctx,
                                  "OO-RUNTIME-CONTROL-002",
                                  ErrorCode::kInvalidArgument,
                                  "While control node has no compiled body plan",
                                  node.node_id,
                                  "control.body_plan",
                                  "Attach a compiled body ExecutionPlan for this control node.");
    }
    const auto predicate_it = options.while_predicates_by_node_id.find(node.node_id);
    if (predicate_it == options.while_predicates_by_node_id.end() || !predicate_it->second) {
        return emit_control_error(ctx,
                                  "OO-RUNTIME-CONTROL-004",
                                  ErrorCode::kInvalidArgument,
                                  "While control node has no predicate",
                                  node.node_id,
                                  "control.predicate",
                                  "Attach a deterministic predicate for this control node.");
    }

    auto run_options = control_run_options_from_spec(node.control, ctx);
    control::StopCondition stop(run_options);
    auto stop_status = stop.validate(node.node_id);
    if (!stop_status.ok()) {
        return emit_control_error(ctx,
                                  "OO-RUNTIME-CONTROL-007",
                                  stop_status.code(),
                                  stop_status.message(),
                                  node.node_id,
                                  stop_status.field_path(),
                                  stop_status.suggestion());
    }

    control::IterationState state(node.node_id);
    for (;;) {
        const auto decision = stop.evaluate(state);
        if (decision.should_stop) {
            if (decision.status == control::ControlRunStatus::kCancelled) {
                state.mark_cancelled();
                merge_runtime_control_attributes(ctx, node.node_id, state);
                return runtime_control_status(ErrorCode::kCancelled,
                                              "While control node was cancelled",
                                              node.node_id,
                                              "control.cancellation",
                                              "Runtime cancellation was requested.");
            }
            if (decision.status == control::ControlRunStatus::kPaused) {
                state.mark_paused(decision.reason);
                merge_runtime_control_attributes(ctx, node.node_id, state);
                return Status::Ok();
            }
            state.mark_stopped(decision.reason);
            merge_runtime_control_attributes(ctx, node.node_id, state);
            return Status::Ok();
        }

        auto predicate = predicate_it->second(state);
        if (predicate.is_error()) {
            state.mark_failed();
            merge_runtime_control_attributes(ctx, node.node_id, state);
            return emit_control_error(ctx,
                                      "OO-RUNTIME-CONTROL-004",
                                      predicate.status().code(),
                                      predicate.status().message(),
                                      node.node_id,
                                      "control.predicate",
                                      predicate.status().suggestion());
        }
        if (!predicate.value()) {
            state.mark_completed(std::string(control::kStopReasonPredicateFalse));
            merge_runtime_control_attributes(ctx, node.node_id, state);
            return Status::Ok();
        }

        const auto iteration_value = control::ControlValue::from_int64(
            static_cast<std::int64_t>(state.iterations()));
        const auto value_description = iteration_value.describe();
        state.set_attribute("last_index", std::to_string(state.iterations()));
        state.set_attribute("last_value", value_description);
        auto inherited = iteration_child_attributes(node.node_id, state.iterations(), iteration_value);
        auto child_plan = child_plan_for_iteration(*body_plan,
                                                   node.node_id,
                                                   state.iterations(),
                                                   value_description);
        auto child_status = execute_child_control_plan(child_plan,
                                                       ctx,
                                                       registry,
                                                       &options,
                                                       node.node_id,
                                                       inherited,
                                                       "control.body_plan");
        if (!child_status.ok()) {
            if (child_status.code() == ErrorCode::kCancelled) {
                state.mark_cancelled();
                merge_runtime_control_attributes(ctx, node.node_id, state);
                return child_status;
            }
            state.mark_failed();
            merge_runtime_control_attributes(ctx, node.node_id, state);
            return emit_control_error(ctx,
                                      "OO-RUNTIME-CONTROL-006",
                                      child_status.code(),
                                      child_status.message(),
                                      node.node_id,
                                      child_status.field_path(),
                                      child_status.suggestion());
        }
        state.record_iteration();
    }
}

[[nodiscard]] Status execute_subworkflow_control_node(
    const compiler::PlanNode& node,
    RunContext& ctx,
    const NodeExecutorRegistry* registry,
    const ControlRuntimeOptions& options) {
    const auto subworkflow_plan = find_subworkflow_plan(options, node.node_id);
    if (subworkflow_plan == nullptr) {
        return emit_control_error(ctx,
                                  "OO-RUNTIME-CONTROL-005",
                                  ErrorCode::kInvalidArgument,
                                  "SubWorkflow control node has no compiled child plan",
                                  node.node_id,
                                  "control.subworkflow_plan",
                                  "Attach a compiled subworkflow ExecutionPlan for this control node.");
    }

    control::IterationState state(node.node_id);
    state.set_attribute("workflow_id", node.control.subworkflow_id);
    state.set_attribute("subworkflow_plan_id", subworkflow_plan->id);
    std::map<std::string, std::string> inherited;
    inherited["control.parent_node_id"] = node.node_id;
    inherited["control.subworkflow_id"] = node.control.subworkflow_id;
    inherited["control.subworkflow.plan_id"] = subworkflow_plan->id;

    auto child_plan = child_plan_for_subworkflow(*subworkflow_plan, node.node_id);
    auto child_status = execute_child_control_plan(child_plan,
                                                   ctx,
                                                   registry,
                                                   &options,
                                                   node.node_id,
                                                   inherited,
                                                   "control.subworkflow_plan");
    if (!child_status.ok()) {
        if (child_status.code() == ErrorCode::kCancelled) {
            state.mark_cancelled();
            merge_runtime_control_attributes(ctx, node.node_id, state);
            return child_status;
        }
        state.mark_failed();
        merge_runtime_control_attributes(ctx, node.node_id, state);
        return emit_control_error(ctx,
                                  "OO-RUNTIME-CONTROL-006",
                                  child_status.code(),
                                  child_status.message(),
                                  node.node_id,
                                  child_status.field_path(),
                                  child_status.suggestion());
    }

    state.record_iteration();
    state.mark_completed();
    auto attributes = runtime_control_attributes(state);
    attributes["control.subworkflow.plan_id"] = subworkflow_plan->id;
    attributes["control.subworkflow_id"] = node.control.subworkflow_id;
    ctx.merge_node_provenance_attributes(node.node_id, std::move(attributes));
    return Status::Ok();
}

[[nodiscard]] Status execute_runtime_control_node(
    const compiler::PlanNode& node,
    RunContext& ctx,
    const NodeExecutorRegistry* registry,
    const ControlRuntimeOptions* options) {
    if (node.control.kind == blueprint::ControlNodeKind::kOptimizer) {
        return emit_control_error(ctx,
                                  "OO-RUNTIME-CONTROL-008",
                                  ErrorCode::kNotImplemented,
                                  "Optimizer control node is not implemented in M12.4",
                                  node.node_id,
                                  "control.optimizer",
                                  "Implement optimizer objective/search-space contracts before enabling runtime execution.");
    }
    if (options == nullptr) {
        return emit_control_error(ctx,
                                  "OO-RUNTIME-CONTROL-001",
                                  ErrorCode::kInvalidArgument,
                                  "Runtime control node requires ControlRuntimeOptions",
                                  node.node_id,
                                  "control_runtime_options",
                                  "Install ControlRuntimeOptions before executing control nodes.");
    }

    switch (node.control.kind) {
        case blueprint::ControlNodeKind::kIf:
            return execute_if_control_node(node, ctx, registry, *options);
        case blueprint::ControlNodeKind::kForEach:
            return execute_foreach_control_node(node, ctx, registry, *options);
        case blueprint::ControlNodeKind::kWhile:
            return execute_while_control_node(node, ctx, registry, *options);
        case blueprint::ControlNodeKind::kSubWorkflow:
            return execute_subworkflow_control_node(node, ctx, registry, *options);
        case blueprint::ControlNodeKind::kNone:
        case blueprint::ControlNodeKind::kOptimizer:
        case blueprint::ControlNodeKind::kUnknown:
            break;
    }
    return Status::Ok();
}

std::string connection_prefix(const compiler::PlanEdge& edge) {
    return "connection." + edge.edge_id;
}

std::map<std::string, std::string> connection_provenance_attributes(
    const compiler::PlanEdge& edge) {
    const auto prefix = connection_prefix(edge);
    std::map<std::string, std::string> attrs;
    attrs[prefix + ".resolution"] = std::string(compiler::to_string(edge.connection.resolution));
    attrs[prefix + ".upstream_schema_id"] = edge.connection.upstream_schema_id;
    attrs[prefix + ".upstream_schema_version"] = edge.connection.upstream_schema_version;
    attrs[prefix + ".downstream_schema_id"] = edge.connection.downstream_schema_id;
    attrs[prefix + ".downstream_schema_version"] = edge.connection.downstream_schema_version;
    attrs[prefix + ".adapter_id"] = edge.connection.adapter_id;
    attrs[prefix + ".adapter_version"] = edge.connection.adapter_version;
    attrs[prefix + ".adapter_lossy"] = edge.connection.adapter_lossy ? "true" : "false";
    attrs[prefix + ".adapter_requires_confirmation"] =
        edge.connection.adapter_requires_confirmation ? "true" : "false";
    attrs[prefix + ".field_binding_count"] = std::to_string(edge.connection.field_bindings.size());
    for (std::size_t i = 0; i < edge.connection.field_bindings.size(); ++i) {
        const auto binding_attrs = edge.connection.field_bindings[i].to_snapshot_attributes(
            prefix + ".field_bindings." + std::to_string(i));
        attrs.insert(binding_attrs.begin(), binding_attrs.end());
    }
    return attrs;
}

Status missing_upstream_payload_status(const compiler::PlanEdge& edge,
                                       const std::string& schema_id) {
    return Status::Error(ErrorCode::kMissingDependency,
                         "M13 connection upstream payload is not available",
                         "runtime",
                         edge.to_node_id,
                         edge.to_pin_id,
                         "edges." + edge.edge_id + ".source",
                         "Execute upstream node first and ensure it writes schema " + schema_id + ".");
}

Status materialize_direct_connection(const compiler::PlanEdge& edge, RunContext& ctx) {
    const auto upstream_schema = edge.connection.upstream_schema_id.empty()
        ? edge.schema_id
        : edge.connection.upstream_schema_id;
    const auto downstream_schema = edge.connection.downstream_schema_id.empty()
        ? edge.schema_id
        : edge.connection.downstream_schema_id;
    if (!ctx.has_data(edge.from_node_id, edge.from_pin_id, upstream_schema, edge.from_type_id)) {
        return missing_upstream_payload_status(edge, upstream_schema);
    }
    auto payload = ctx.get_data(edge.from_node_id, edge.from_pin_id, upstream_schema, edge.from_type_id);
    ctx.put_data(edge.to_node_id, edge.to_pin_id, downstream_schema, edge.to_type_id, std::move(payload));
    auto attrs = connection_provenance_attributes(edge);
    attrs[connection_prefix(edge) + ".materialized"] = "true";
    ctx.merge_node_provenance_attributes(edge.to_node_id, std::move(attrs));
    return Status::Ok();
}

enum class JsonPathReadCode {
    kOk,
    kInvalidPath,
    kMissing,
    kTypeMismatch,
};

struct JsonPathReadResult {
    JsonPathReadCode code = JsonPathReadCode::kInvalidPath;
    nlohmann::json value;
    std::string token;
    std::string traversed_path;
};

bool parse_array_index(std::string_view token, std::size_t& index) noexcept {
    if (token.empty()) return false;
    std::size_t parsed = 0;
    for (const char ch : token) {
        if (ch < '0' || ch > '9') return false;
        const auto digit = static_cast<std::size_t>(ch - '0');
        if (parsed > (std::numeric_limits<std::size_t>::max() - digit) / 10U) return false;
        parsed = parsed * 10U + digit;
    }
    index = parsed;
    return true;
}

JsonPathReadResult read_json_path(const nlohmann::json& root, const std::string& path) {
    if (path.empty() || path.front() == '.' || path.back() == '.') {
        return JsonPathReadResult{JsonPathReadCode::kInvalidPath, {}, {}, {}};
    }
    const nlohmann::json* current = &root;
    std::stringstream stream(path);
    std::string token;
    std::string traversed;
    while (std::getline(stream, token, '.')) {
        if (token.empty()) {
            return JsonPathReadResult{JsonPathReadCode::kInvalidPath, {}, token, traversed};
        }
        if (current->is_object()) {
            const auto it = current->find(token);
            if (it == current->end()) {
                return JsonPathReadResult{JsonPathReadCode::kMissing, {}, token, traversed};
            }
            current = &(*it);
        } else if (current->is_array()) {
            std::size_t index = 0;
            if (!parse_array_index(token, index)) {
                return JsonPathReadResult{JsonPathReadCode::kTypeMismatch, {}, token, traversed};
            }
            if (index >= current->size()) {
                return JsonPathReadResult{JsonPathReadCode::kMissing, {}, token, traversed};
            }
            current = &((*current)[index]);
        } else {
            return JsonPathReadResult{JsonPathReadCode::kTypeMismatch, {}, token, traversed};
        }
        if (!traversed.empty()) traversed += '.';
        traversed += token;
    }
    return JsonPathReadResult{JsonPathReadCode::kOk, *current, {}, traversed};
}

Status mapping_status(ErrorCode code,
                      std::string message,
                      const compiler::PlanEdge& edge,
                      const contracts::FieldBinding& binding,
                      std::string_view suffix,
                      std::string suggestion);

Status write_json_path(nlohmann::json& root,
                       const std::string& path,
                       nlohmann::json value,
                       const compiler::PlanEdge& edge,
                       const contracts::FieldBinding& binding) {
    if (path.empty() || path.front() == '.' || path.back() == '.') {
        return mapping_status(ErrorCode::kInvalidArgument,
                              "M16 declarative mapping target path is invalid",
                              edge,
                              binding,
                              ".target_field",
                              "Use a non-empty dot path without empty segments.");
    }
    if (!root.is_object()) {
        return mapping_status(ErrorCode::kTypeMismatch,
                              "M16 declarative mapping target payload is not a JSON object",
                              edge,
                              binding,
                              ".target_field",
                              "Use object payloads for field-level mapping overlays.");
    }

    nlohmann::json* current = &root;
    std::stringstream stream(path);
    std::string token;
    std::vector<std::string> tokens;
    while (std::getline(stream, token, '.')) {
        if (token.empty()) {
            return mapping_status(ErrorCode::kInvalidArgument,
                                  "M16 declarative mapping target path is invalid",
                                  edge,
                                  binding,
                                  ".target_field",
                                  "Use dot paths without empty segments.");
        }
        tokens.push_back(std::move(token));
    }

    for (std::size_t index = 0; index < tokens.size(); ++index) {
        const bool leaf = index + 1U == tokens.size();
        const auto& key = tokens[index];
        if (leaf) {
            (*current)[key] = std::move(value);
            return Status::Ok();
        }
        auto& next = (*current)[key];
        if (next.is_null()) {
            next = nlohmann::json::object();
        }
        if (!next.is_object()) {
            return mapping_status(ErrorCode::kTypeMismatch,
                                  "M16 declarative mapping target path traversed a non-object value",
                                  edge,
                                  binding,
                                  ".target_field",
                                  "Do not map into a child field of an existing scalar or array value.");
        }
        current = &next;
    }
    return Status::Ok();
}

nlohmann::json fixed_value_to_json(const std::string& value) {
    auto parsed = nlohmann::json::parse(value, nullptr, false);
    if (!parsed.is_discarded()) return parsed;
    return value;
}

std::string binding_field_path(const compiler::PlanEdge& edge,
                               const contracts::FieldBinding& binding,
                               std::string_view suffix = {}) {
    std::string path = "edges." + edge.edge_id + ".field_bindings." + binding.target_field;
    path.append(suffix);
    return path;
}

Status mapping_status(ErrorCode code,
                      std::string message,
                      const compiler::PlanEdge& edge,
                      const contracts::FieldBinding& binding,
                      std::string_view suffix,
                      std::string suggestion) {
    return Status::Error(code,
                         std::move(message),
                         "runtime",
                         edge.to_node_id,
                         edge.to_pin_id,
                         binding_field_path(edge, binding, suffix),
                         std::move(suggestion));
}

bool contains_nul(std::string_view text) noexcept {
    return text.find('\0') != std::string_view::npos;
}

bool is_ascii_space(char ch) noexcept {
    return ch == ' ' || ch == '\t' || ch == '\n' || ch == '\r' || ch == '\f' || ch == '\v';
}

std::optional<double> parse_finite_double(std::string_view text) noexcept {
    if (text.empty()) return std::nullopt;
    const std::string copy(text);
    errno = 0;
    const char* begin = copy.c_str();
    char* end = nullptr;
    const double value = std::strtod(begin, &end);
    if (begin == end || errno == ERANGE || !std::isfinite(value)) return std::nullopt;
    while (end != nullptr && *end != '\0') {
        if (!is_ascii_space(*end)) return std::nullopt;
        ++end;
    }
    return value;
}

struct MappingValue {
    bool present = false;
    nlohmann::json value;
};

Status json_path_status(const compiler::PlanEdge& edge,
                        const contracts::FieldBinding& binding,
                        const JsonPathReadResult& read,
                        std::string_view suffix,
                        std::string_view operation_name) {
    if (read.code == JsonPathReadCode::kInvalidPath) {
        return mapping_status(ErrorCode::kInvalidArgument,
                              "M16 declarative mapping path is invalid",
                              edge,
                              binding,
                              suffix,
                              "Use a non-empty dot path without empty segments for " +
                                  std::string(operation_name) + ".");
    }
    if (read.code == JsonPathReadCode::kTypeMismatch) {
        return mapping_status(ErrorCode::kTypeMismatch,
                              "M16 declarative mapping path traversed a non-container value",
                              edge,
                              binding,
                              suffix,
                              "Select through JSON objects or arrays only.");
    }
    return Status::Ok();
}

Status resolve_binding_source(const compiler::PlanEdge& edge,
                              const contracts::FieldBinding& binding,
                              const nlohmann::json& source_json,
                              MappingValue& output) {
    if (binding.target_field.empty()) {
        return mapping_status(ErrorCode::kInvalidArgument,
                              "M16 declarative mapping target field is empty",
                              edge,
                              binding,
                              ".target_field",
                              "Regenerate the ExecutionPlan from validated field bindings.");
    }
    if (binding.source.type == contracts::BindingSourceType::kFixedValue) {
        output.present = true;
        output.value = fixed_value_to_json(binding.source.value);
        return Status::Ok();
    }
    if (binding.source.type == contracts::BindingSourceType::kUpstreamField) {
        const auto read = read_json_path(source_json, binding.source.field_path);
        if (read.code == JsonPathReadCode::kOk) {
            output.present = true;
            output.value = read.value;
            return Status::Ok();
        }
        if (read.code == JsonPathReadCode::kMissing) {
            output.present = false;
            output.value = nullptr;
            return Status::Ok();
        }
        return json_path_status(edge, binding, read, ".source.field_path", "upstream_field");
    }
    return mapping_status(ErrorCode::kNotImplemented,
                          "M16 declarative binding source is not supported by Runtime",
                          edge,
                          binding,
                          ".source.type",
                          "Use fixed_value or upstream_field here, or register an adapter.");
}

Status apply_numeric_mapping(nlohmann::json& value,
                             double argument,
                             contracts::MappingOperationKind kind,
                             const compiler::PlanEdge& edge,
                             const contracts::FieldBinding& binding,
                             std::string_view suffix) {
    if (value.is_number()) {
        const double input = value.get<double>();
        if (!std::isfinite(input)) {
            return mapping_status(ErrorCode::kInvalidArgument,
                                  "M16 numeric mapping input is not finite",
                                  edge,
                                  binding,
                                  suffix,
                                  "Reject NaN and Infinity before declarative mapping.");
        }
        const double output =
            kind == contracts::MappingOperationKind::kScale ? input * argument : input + argument;
        if (!std::isfinite(output)) {
            return mapping_status(ErrorCode::kInvalidArgument,
                                  "M16 numeric mapping produced a non-finite value",
                                  edge,
                                  binding,
                                  suffix,
                                  "Use bounded numeric mapping parameters and inputs.");
        }
        value = output;
        return Status::Ok();
    }
    if (value.is_array()) {
        for (std::size_t i = 0; i < value.size(); ++i) {
            std::string element_suffix(suffix);
            element_suffix += ".value[";
            element_suffix += std::to_string(i);
            element_suffix += "]";
            auto status = apply_numeric_mapping(value[i], argument, kind, edge, binding, element_suffix);
            if (!status.ok()) return status;
        }
        return Status::Ok();
    }
    return mapping_status(ErrorCode::kTypeMismatch,
                          "M16 numeric mapping requires a number or numeric array",
                          edge,
                          binding,
                          suffix,
                          "Use scale/offset only for numeric JSON values or numeric arrays.");
}

Status apply_mapping_operations(const compiler::PlanEdge& edge,
                                const contracts::FieldBinding& binding,
                                MappingValue& current) {
    for (std::size_t i = 0; i < binding.mapping.operations.size(); ++i) {
        const auto& op = binding.mapping.operations[i];
        const auto op_suffix = ".mapping." + std::to_string(i);
        if (op.kind == contracts::MappingOperationKind::kUnknown) {
            return mapping_status(ErrorCode::kInvalidArgument,
                                  "M16 declarative mapping operation kind is unknown",
                                  edge,
                                  binding,
                                  op_suffix + ".kind",
                                  "Use a supported M16.1 declarative mapping operation.");
        }
        if (contracts::is_deferred_mapping_operation(op.kind)) {
            return mapping_status(ErrorCode::kNotImplemented,
                                  "M16 declarative mapping operation is deferred",
                                  edge,
                                  binding,
                                  op_suffix + ".kind",
                                  "Use an adapter for unit conversion, reshape, slice, merge, or split.");
        }
        if (!contracts::is_supported_declarative_mapping_operation(op.kind)) {
            return mapping_status(ErrorCode::kNotImplemented,
                                  "M16 declarative mapping operation is not supported by Runtime",
                                  edge,
                                  binding,
                                  op_suffix + ".kind",
                                  "Use a registered adapter for unsupported mapping operations.");
        }
        if (contains_nul(op.argument)) {
            return mapping_status(ErrorCode::kInvalidArgument,
                                  "M16 declarative mapping argument contains NUL",
                                  edge,
                                  binding,
                                  op_suffix + ".argument",
                                  "Use text-safe mapping arguments only.");
        }
        if (contracts::mapping_operation_requires_argument(op.kind) && op.argument.empty()) {
            return mapping_status(ErrorCode::kInvalidArgument,
                                  "M16 declarative mapping operation requires an argument",
                                  edge,
                                  binding,
                                  op_suffix + ".argument",
                                  "Provide the required mapping argument.");
        }

        switch (op.kind) {
            case contracts::MappingOperationKind::kRename:
                break;
            case contracts::MappingOperationKind::kDefaultValue:
                if (!current.present || current.value.is_null()) {
                    current.present = true;
                    current.value = fixed_value_to_json(op.argument);
                }
                break;
            case contracts::MappingOperationKind::kSelect: {
                if (!current.present) break;
                const auto read = read_json_path(current.value, op.argument);
                if (read.code == JsonPathReadCode::kOk) {
                    current.value = read.value;
                    current.present = true;
                    break;
                }
                if (read.code == JsonPathReadCode::kMissing) {
                    current.present = false;
                    current.value = nullptr;
                    break;
                }
                return json_path_status(edge, binding, read, op_suffix + ".argument", "select");
            }
            case contracts::MappingOperationKind::kScale:
            case contracts::MappingOperationKind::kOffset: {
                if (!current.present) {
                    return mapping_status(ErrorCode::kMissingDependency,
                                          "M16 numeric mapping input is missing",
                                          edge,
                                          binding,
                                          op_suffix + ".argument",
                                          "Provide the upstream field before scale/offset or place default_value first.");
                }
                const auto numeric_argument = parse_finite_double(op.argument);
                if (!numeric_argument.has_value()) {
                    return mapping_status(ErrorCode::kInvalidArgument,
                                          "M16 numeric mapping argument must be a finite number",
                                          edge,
                                          binding,
                                          op_suffix + ".argument",
                                          "Use a finite floating point value such as 1.0 or -3.5.");
                }
                auto status = apply_numeric_mapping(current.value,
                                                    *numeric_argument,
                                                    op.kind,
                                                    edge,
                                                    binding,
                                                    op_suffix);
                if (!status.ok()) return status;
                break;
            }
            case contracts::MappingOperationKind::kSlice:
            case contracts::MappingOperationKind::kReshape:
            case contracts::MappingOperationKind::kUnitConvert:
            case contracts::MappingOperationKind::kMerge:
            case contracts::MappingOperationKind::kSplit:
            case contracts::MappingOperationKind::kUnknown:
                break;
        }
    }
    return Status::Ok();
}

Status materialize_declarative_mapping(const compiler::PlanEdge& edge, RunContext& ctx) {
    const auto upstream_schema = edge.connection.upstream_schema_id.empty()
        ? edge.schema_id
        : edge.connection.upstream_schema_id;
    const auto downstream_schema = edge.connection.downstream_schema_id.empty()
        ? edge.schema_id
        : edge.connection.downstream_schema_id;
    if (!ctx.has_data(edge.from_node_id, edge.from_pin_id, upstream_schema, edge.from_type_id)) {
        return missing_upstream_payload_status(edge, upstream_schema);
    }
    const auto payload = ctx.get_data(edge.from_node_id, edge.from_pin_id, upstream_schema, edge.from_type_id);
    const auto text = std::string(payload.begin(), payload.end());
    const auto source_json = nlohmann::json::parse(text, nullptr, false);
    if (source_json.is_discarded() || !source_json.is_object()) {
        return Status::Error(ErrorCode::kInvalidArgument,
                             "M13 declarative mapping requires JSON object payload",
                             "runtime",
                             edge.to_node_id,
                             edge.to_pin_id,
                             "edges." + edge.edge_id + ".payload",
                             "Use an adapter for binary or schema-private payloads.");
    }

    nlohmann::json target = nlohmann::json::object();
    if (ctx.has_data(edge.to_node_id, edge.to_pin_id, downstream_schema, edge.to_type_id)) {
        const auto existing_payload = ctx.get_data(edge.to_node_id,
                                                   edge.to_pin_id,
                                                   downstream_schema,
                                                   edge.to_type_id);
        const auto existing_text = std::string(existing_payload.begin(), existing_payload.end());
        target = nlohmann::json::parse(existing_text, nullptr, false);
        if (target.is_discarded() || !target.is_object()) {
            return Status::Error(ErrorCode::kInvalidArgument,
                                 "M16 declarative mapping target overlay requires JSON object payload",
                                 "runtime",
                                 edge.to_node_id,
                                 edge.to_pin_id,
                                 "edges." + edge.edge_id + ".target",
                                 "Provide a UTF-8 JSON object as the node default payload.");
        }
    }
    for (const auto& binding : edge.connection.field_bindings) {
        MappingValue value;
        auto status = resolve_binding_source(edge, binding, source_json, value);
        if (!status.ok()) return status;
        status = apply_mapping_operations(edge, binding, value);
        if (!status.ok()) return status;
        if (!value.present) {
            return mapping_status(ErrorCode::kMissingDependency,
                                  "M16 declarative mapping source field is missing",
                                  edge,
                                  binding,
                                  ".source.field_path",
                                  "Connect a payload that exposes the declared upstream field, add default_value, or use an adapter.");
        }
        status = write_json_path(target, binding.target_field, std::move(value.value), edge, binding);
        if (!status.ok()) return status;
    }

    const auto output = target.dump();
    ctx.put_data(edge.to_node_id, edge.to_pin_id, downstream_schema, edge.to_type_id,
                 RunContext::DataPayload(output.begin(), output.end()));
    auto attrs = connection_provenance_attributes(edge);
    attrs[connection_prefix(edge) + ".materialized"] = "true";
    ctx.merge_node_provenance_attributes(edge.to_node_id, std::move(attrs));
    return Status::Ok();
}

Status materialize_adapter_connection(const compiler::PlanEdge& edge,
                                      RunContext& ctx,
                                      const ContractAdapterExecutorRegistry* registry) {
    if (edge.connection.adapter_id.empty()) {
        return Status::Error(ErrorCode::kInvalidArgument,
                             "M13 adapter connection requires adapter_id",
                             "runtime",
                             edge.to_node_id,
                             edge.to_pin_id,
                             "edges." + edge.edge_id + ".connection.adapter_id",
                             "Regenerate the ExecutionPlan from GraphCompiler with an adapter choice.");
    }
    if (registry == nullptr) {
        return Status::Error(ErrorCode::kInvalidArgument,
                             "M13 adapter executor registry is not installed",
                             "runtime",
                             edge.to_node_id,
                             edge.to_pin_id,
                             "contract_adapter_executor_registry",
                             "Install a ContractAdapterExecutorRegistry before executing adapter connections.");
    }
    const auto* executor = registry->find_executor(edge.connection.adapter_id);
    if (executor == nullptr) {
        return Status::Error(ErrorCode::kInvalidArgument,
                             "M13 adapter executor is not registered",
                             "runtime",
                             edge.to_node_id,
                             edge.to_pin_id,
                             "adapters." + edge.connection.adapter_id,
                             "Register an executor for adapter " + edge.connection.adapter_id + ".");
    }

    const auto status = (*executor)(edge, ctx);
    if (!status.ok()) return status;

    const auto downstream_schema = edge.connection.downstream_schema_id.empty()
        ? edge.schema_id
        : edge.connection.downstream_schema_id;
    if (!ctx.has_data(edge.to_node_id, edge.to_pin_id, downstream_schema, edge.to_type_id)) {
        return Status::Error(ErrorCode::kInvalidArgument,
                             "M13 adapter did not write the expected downstream payload",
                             "runtime",
                             edge.to_node_id,
                             edge.to_pin_id,
                             "edges." + edge.edge_id + ".adapter_output",
                             "Adapter output must match downstream schema " + downstream_schema + ".");
    }

    auto attrs = connection_provenance_attributes(edge);
    attrs[connection_prefix(edge) + ".adapter_executed"] = "true";
    ctx.merge_node_provenance_attributes(edge.to_node_id, std::move(attrs));
    return Status::Ok();
}

Status materialize_m13_edge(const compiler::PlanEdge& edge,
                            RunContext& ctx,
                            const ContractAdapterExecutorRegistry* registry,
                            AdapterMaterializationMode mode) {
    switch (edge.connection.resolution) {
        case compiler::PlanConnectionResolution::kUnknown:
            return Status::Ok();
        case compiler::PlanConnectionResolution::kDirectBinding:
            return materialize_direct_connection(edge, ctx);
        case compiler::PlanConnectionResolution::kDeclarativeMapping:
            return materialize_declarative_mapping(edge, ctx);
        case compiler::PlanConnectionResolution::kAdapter:
            if (mode == AdapterMaterializationMode::kSkipAdapters) return Status::Ok();
            return materialize_adapter_connection(edge, ctx, registry);
        case compiler::PlanConnectionResolution::kRejected:
            return Status::Error(ErrorCode::kInvalidArgument,
                                 "M13 rejected connection cannot be executed",
                                 "runtime",
                                 edge.to_node_id,
                                 edge.to_pin_id,
                                 "edges." + edge.edge_id + ".connection.resolution",
                                 "Regenerate the ExecutionPlan with a valid direct binding, mapping, or adapter.");
    }
    return Status::Ok();
}

Status materialize_m13_inputs_for_node(const compiler::PlanNode& node,
                                       const IncomingEdgeMap& incoming_edges,
                                       RunContext& ctx,
                                       const ContractAdapterExecutorRegistry* registry,
                                       AdapterMaterializationMode mode) {
    const auto it = incoming_edges.find(node.node_id);
    if (it == incoming_edges.end()) return Status::Ok();
    for (const auto* edge : it->second) {
        if (edge == nullptr) continue;
        auto status = materialize_m13_edge(*edge, ctx, registry, mode);
        if (!status.ok()) return status;
    }
    return Status::Ok();
}

}  // namespace

Status materialize_plan_node_inputs(
    const compiler::ExecutionPlan& plan,
    const compiler::PlanNode& node,
    RunContext& context,
    const ContractAdapterExecutorRegistry* adapter_registry) {
    IncomingEdgeMap incoming_edges;
    for (const auto& edge : plan.edges) {
        if (edge.kind == blueprint::EdgeKind::kData && edge.to_node_id == node.node_id) {
            incoming_edges[node.node_id].push_back(&edge);
        }
    }
    return materialize_m13_inputs_for_node(
        node, incoming_edges, context, adapter_registry,
        AdapterMaterializationMode::kExecuteAdapters);
}

bool NodeExecutorRegistry::register_executor(std::string manifest_node_id, NodeExecutor executor) {
    if (manifest_node_id.empty() || !executor) return false;
    auto inserted = executors_.emplace(std::move(manifest_node_id), std::move(executor));
    return inserted.second;
}

const NodeExecutor* NodeExecutorRegistry::find_executor(std::string_view manifest_node_id) const noexcept {
    const auto it = executors_.find(std::string(manifest_node_id));
    if (it == executors_.end()) return nullptr;
    return &it->second;
}

void NodeExecutorRegistry::clear() noexcept {
    executors_.clear();
}

bool ContractAdapterExecutorRegistry::register_executor(
    std::string adapter_id,
    ContractAdapterExecutor executor) {
    if (adapter_id.empty() || !executor) return false;
    auto inserted = executors_.emplace(std::move(adapter_id), std::move(executor));
    return inserted.second;
}

const ContractAdapterExecutor* ContractAdapterExecutorRegistry::find_executor(
    std::string_view adapter_id) const noexcept {
    const auto it = executors_.find(std::string(adapter_id));
    if (it == executors_.end()) return nullptr;
    return &it->second;
}

void ContractAdapterExecutorRegistry::clear() noexcept {
    executors_.clear();
}

// =============================================================================
// execute — 主入口
// =============================================================================

ExecutionResult DAGExecutor::execute(
    const SimpleExecutionPlan& plan,
    RunContext& ctx)
{
    ExecutionResult result;
    result.total_tasks = plan.nodes.size();
    if (plan.nodes.empty()) {
        result.all_succeeded = true;
        return result;
    }

    ctx.logger().info("DAG 执行开始: " + plan.workflow_name);

    // 必须预先设置 thread_pool
    std::unique_ptr<concurrency::ThreadPool> fallback_pool;
    auto* pool = ctx.thread_pool();
    if (!pool) {
        ctx.logger().warning("DAGExecutor: RunContext 未设置 thread_pool，使用本地临时线程池");
        fallback_pool = std::make_unique<concurrency::ThreadPool>();
        pool = fallback_pool.get();
    }

    auto* cache = ctx.cache_store();

    // --- 1. Scheduler 注册所有任务及其依赖 ---
    Scheduler scheduler;

    // 节点信息（用于 ExecutionEvent）
    std::unordered_map<TaskId, std::string> node_names;
    std::unordered_map<TaskId, std::function<void()>> callbacks;
    for (const auto& pnode : plan.nodes) {
        scheduler.register_task(pnode.id, pnode.dependencies);
        callbacks[pnode.id]   = pnode.execute;
        node_names[pnode.id]  = pnode.name.empty() ? ("#" + std::to_string(pnode.id)) : pnode.name;
    }

    // --- 2. 执行状态 ---
    std::atomic<int> running{0};
    std::atomic<std::size_t> succeeded{0};
    std::atomic<std::size_t> failed{0};
    std::atomic<std::size_t> cancelled{0};
    std::atomic<std::size_t> paused{0};
    std::atomic<std::size_t> skipped{0};       // 缓存命中
    std::atomic<std::size_t> skipped_resume{0};

    // 辅助：发出事件
    auto emit = [&](ExecutionEvent::Type type, TaskId id, std::string msg = "") {
        ExecutionEvent ev;
        ev.type      = type;
        ev.task_id   = id;
        ev.run_id    = ctx.run_id();
        ev.node_name = node_names.count(id) ? node_names[id] : "";
        ev.node_id   = ev.node_name;
        ev.message   = std::move(msg);
        ev.timestamp = std::chrono::system_clock::now();
        ctx.emit_event(ev);
    };

    auto mark_paused_boundary = [&]() {
        if (!ctx.pause_requested()) return false;
        if (paused.load(std::memory_order_acquire) == 0) {
            const auto pending = scheduler.pending_count();
            paused.store(pending == 0 ? 1 : pending, std::memory_order_release);
            ctx.mark_paused(pause_checkpoint_id(ctx, plan.workflow_name));
            emit(ExecutionEvent::Type::kRunPaused, 0, ctx.pause_reason());
        }
        return true;
    };

    // --- 3. 提交就绪任务 ---
    auto submit_ready = [&](TaskId id) {
        const auto node_id = node_names.count(id) ? node_names[id] : std::to_string(id);
        if (ctx.should_skip_resume_completed_node(node_id)) {
            skipped_resume.fetch_add(1, std::memory_order_relaxed);
            const auto checkpoint = ctx.resume_checkpoint();
            emit(ExecutionEvent::Type::kTaskSkippedByResume,
                 id,
                 checkpoint.has_value() ? checkpoint->checkpoint_id : std::string{});
            scheduler.mark_completed(id, true);
            return;
        }
        if (ctx.cancellation_token().is_cancelled()) {
            scheduler.mark_cancelled(id);
            return;
        }

        // 缓存检查（M10：缓存命中 → SkippedByCache）
        if (cache) {
            // 使用节点名 + 空 fingerprint 做查找（M10 完整实现需要从 ExecutionPlan 传入 fingerprint）
            // MVP: cache 可用但 fingerprint 暂未从 plan 传入 → 跳过缓存
            // M10 完成后：CacheKey ck{fingerprint, node_name, version}; if (cache->exists(ck)) → skip
            // 当前阶段：保留接口，skipped_by_cache 计数为零（直到 M10 传入 fingerprint）
            (void)cache;
        }

        emit(ExecutionEvent::Type::kTaskStarted, id);
        running.fetch_add(1, std::memory_order_release);
        const bool submitted = pool->submit_detached(concurrency::TaskPriority::kNormal,
            [&, id]() {
                bool ok = false;
                std::string error_msg;
                try {
                    auto& fn = callbacks[id];
                    if (fn) fn();
                    ok = true;
                } catch (const std::exception& e) {
                    error_msg = e.what();
                    ok = false;
                } catch (...) {
                    error_msg = "未知异常";
                    ok = false;
                }

                if (ok) {
                    succeeded.fetch_add(1, std::memory_order_relaxed);
                    emit(ExecutionEvent::Type::kTaskCompleted, id);
                } else {
                    failed.fetch_add(1, std::memory_order_relaxed);
                    emit(ExecutionEvent::Type::kTaskFailed, id, error_msg);
                    // 生成诊断
                    try {
                        auto status = Status::Error(ErrorCode::kTaskFailed,
                            error_msg, "runtime", std::to_string(id), "", "", "");
                        auto diag = diagnostics::Diagnostic::from_status(
                            status, ctx.run_id(), std::to_string(id));
                        ctx.diagnostic_sink().emit(std::move(diag));
                    } catch (...) {}
                }

                scheduler.mark_completed(id, ok);
                running.fetch_sub(1, std::memory_order_release);
            });
        if (!submitted) {
            failed.fetch_add(1, std::memory_order_relaxed);
            running.fetch_sub(1, std::memory_order_release);
            emit(ExecutionEvent::Type::kTaskFailed, id, "线程池拒绝");
            scheduler.mark_completed(id, false);
        }
    };

    // --- 4. 启动初始就绪任务 ---
    emit(ExecutionEvent::Type::kRunStarted, 0, plan.workflow_name);
    if (!mark_paused_boundary()) {
        auto initial = scheduler.take_ready_tasks();
        record_scheduler_batch_trace(ctx,
                                     initial.size(),
                                     scheduler.pending_count(),
                                     running.load(std::memory_order_acquire));
        for (auto id : initial) {
            if (ctx.pause_requested()) break;
            submit_ready(id);
        }
    }

    // --- 5. 主调度循环 ---
    while (running.load(std::memory_order_acquire) > 0
           || !scheduler.all_done())
    {
        if (ctx.cancellation_token().is_cancelled()
            && running.load(std::memory_order_acquire) == 0) {
            emit(ExecutionEvent::Type::kRunCancelled, 0);
            break;
        }
        if (running.load(std::memory_order_acquire) == 0 && mark_paused_boundary()) {
            break;
        }

        auto batch = scheduler.take_ready_tasks();
        record_scheduler_batch_trace(ctx,
                                     batch.size(),
                                     scheduler.pending_count(),
                                     running.load(std::memory_order_acquire));
        for (auto id : batch) {
            if (ctx.pause_requested()) break;
            submit_ready(id);
        }

        // 收集被取消/跳过任务
        auto cancel_batch = scheduler.take_cancelled_tasks();
        for (auto id : cancel_batch) {
            emit(ExecutionEvent::Type::kTaskCancelled, id);
        }
        cancelled.fetch_add(static_cast<std::size_t>(cancel_batch.size()),
                            std::memory_order_relaxed);

        if (batch.empty() && cancel_batch.empty()
            && running.load(std::memory_order_acquire) > 0) {
            scheduler.wait_for_work(10);
        }
    }

    // 最后一轮清理
    auto final_cancel = scheduler.take_cancelled_tasks();
    for (auto id : final_cancel) {
        emit(ExecutionEvent::Type::kTaskCancelled, id);
    }
    cancelled.fetch_add(static_cast<std::size_t>(final_cancel.size()),
                        std::memory_order_relaxed);

    // --- 6. 汇总结果 ---
    mark_paused_boundary();

    result.succeeded         = succeeded.load();
    result.failed            = failed.load();
    result.cancelled         = cancelled.load();
    result.paused            = paused.load();
    result.skipped_by_cache  = skipped.load();
    result.skipped_by_resume = skipped_resume.load();
    result.all_succeeded = (result.failed == 0
                         && result.cancelled == 0
                         && result.paused == 0
                         && result.succeeded + result.skipped_by_cache
                                + result.skipped_by_resume == result.total_tasks);

    if (result.paused == 0) {
        emit(ExecutionEvent::Type::kRunCompleted, 0);
    }
    ctx.logger().info("DAG 执行完成: " + plan.workflow_name
                      + " (成功:" + std::to_string(result.succeeded)
                      + " 跳过:" + std::to_string(result.skipped_by_cache)
                      + " 失败:" + std::to_string(result.failed)
                      + " 取消:" + std::to_string(result.cancelled) + ")");

    return result;
}

ExecutionResult DAGExecutor::execute(
    const compiler::ExecutionPlan& plan,
    RunContext& ctx)
{
    RuntimeSnapshotSession snapshot_session(ctx, plan);
    auto reject = [&](std::string code,
                      std::string message,
                      std::string node_id = {},
                      std::string pin_id = {},
                      std::string field_path = {},
                      std::string suggestion = {}) {
        auto result = reject_plan(ctx, plan, std::move(code), std::move(message),
                                  std::move(node_id), std::move(pin_id),
                                  std::move(field_path), std::move(suggestion));
        snapshot_session.write(result);
        return result;
    };

    if (plan.nodes.empty()) {
        return reject("OO-RUNTIME-PLAN-001", "ExecutionPlan has no nodes",
                      {}, {}, "nodes", "Compile a non-empty graph before runtime execution.");
    }
    if (plan.topological_order.empty()) {
        return reject("OO-RUNTIME-PLAN-002", "ExecutionPlan missing topological_order",
                      {}, {}, "topological_order", "Run GraphCompiler and preserve topological_order.");
    }

    std::unordered_map<std::string, const compiler::PlanNode*> nodes;
    nodes.reserve(plan.nodes.size());
    for (const auto& node : plan.nodes) {
        if (node.node_id.empty()) {
            return reject("OO-RUNTIME-PLAN-003", "ExecutionPlan node has empty node_id",
                          {}, {}, "nodes[].node_id", "Every PlanNode must keep its graph node_id.");
        }
        auto inserted = nodes.emplace(node.node_id, &node);
        if (!inserted.second) {
            return reject("OO-RUNTIME-PLAN-004", "ExecutionPlan has duplicate node_id",
                          node.node_id, {}, "nodes[].node_id", "Ensure GraphCompiler emits unique node ids.");
        }
    }

    std::unordered_set<std::string> topo_seen;
    std::unordered_map<std::string, std::size_t> topo_index;
    topo_seen.reserve(plan.topological_order.size());
    topo_index.reserve(plan.topological_order.size());
    for (std::size_t index = 0; index < plan.topological_order.size(); ++index) {
        const auto& node_id = plan.topological_order[index];
        if (nodes.find(node_id) == nodes.end()) {
            return reject("OO-RUNTIME-PLAN-005",
                          "topological_order references missing node", node_id, {},
                          "topological_order", "Regenerate the ExecutionPlan from GraphCompiler.");
        }
        const auto inserted = topo_seen.insert(node_id);
        if (!inserted.second) {
            return reject("OO-RUNTIME-PLAN-010",
                          "topological_order contains duplicate node", node_id, {},
                          "topological_order", "Ensure every PlanNode appears exactly once in topological_order.");
        }
        topo_index.emplace(node_id, index);
    }
    if (topo_seen.size() != nodes.size()) {
        return reject("OO-RUNTIME-PLAN-006",
                      "topological_order does not cover every node", {}, {}, "topological_order",
                      "Ensure every PlanNode appears exactly once in topological_order.");
    }

    const auto inherited_control_attributes = inherited_control_provenance_attributes(ctx);
    ctx.clear_data_input_bindings();
    ctx.clear_node_provenance_attributes();
    for (const auto& [node_id, attributes] : inherited_control_attributes) {
        ctx.merge_node_provenance_attributes(node_id, attributes);
    }
    std::unordered_map<std::string, std::vector<std::string>> dependencies;
    std::unordered_map<std::string, std::vector<DataInputBinding>> data_bindings;
    IncomingEdgeMap incoming_edges;
    for (const auto& edge : plan.edges) {
        const auto from_it = nodes.find(edge.from_node_id);
        const auto to_it = nodes.find(edge.to_node_id);
        if (from_it == nodes.end() || to_it == nodes.end()) {
            return reject("OO-RUNTIME-PLAN-007",
                          "ExecutionPlan edge references missing node",
                          to_it == nodes.end() ? edge.to_node_id : edge.from_node_id,
                          {}, "edges[].node_id", "Regenerate the ExecutionPlan from GraphCompiler.");
        }
        if (!has_pin(*from_it->second, edge.from_pin_id)) {
            return reject("OO-RUNTIME-PLAN-008",
                          "ExecutionPlan edge references missing source pin",
                          edge.from_node_id, edge.from_pin_id, "edges[].from_pin_id",
                          "Regenerate the ExecutionPlan from GraphCompiler.");
        }
        if (!has_pin(*to_it->second, edge.to_pin_id)) {
            return reject("OO-RUNTIME-PLAN-009",
                          "ExecutionPlan edge references missing target pin",
                          edge.to_node_id, edge.to_pin_id, "edges[].to_pin_id",
                          "Regenerate the ExecutionPlan from GraphCompiler.");
        }
        if (edge.kind == blueprint::EdgeKind::kData) {
            const auto from_order = topo_index.at(edge.from_node_id);
            const auto to_order = topo_index.at(edge.to_node_id);
            if (from_order >= to_order) {
                return reject("OO-RUNTIME-PLAN-011",
                              "ExecutionPlan data edge violates topological_order",
                              edge.to_node_id, edge.to_pin_id, "topological_order",
                              "Regenerate the ExecutionPlan so every data edge source appears before its target.");
            }
            dependencies[edge.to_node_id].push_back(edge.from_node_id);
            DataInputBinding binding;
            binding.target_pin_id = edge.to_pin_id;
            binding.source_node_id = edge.from_node_id;
            binding.source_pin_id = edge.from_pin_id;
            binding.schema_id =
                edge.connection.resolution != compiler::PlanConnectionResolution::kUnknown &&
                    !edge.connection.upstream_schema_id.empty()
                    ? edge.connection.upstream_schema_id
                    : edge.schema_id;
            binding.source_type_id = edge.from_type_id;
            binding.target_type_id = edge.to_type_id;
            data_bindings[edge.to_node_id].push_back(std::move(binding));
            incoming_edges[edge.to_node_id].push_back(&edge);
        }
    }
    for (auto& entry : data_bindings) {
        ctx.set_data_input_bindings(entry.first, std::move(entry.second));
    }

    ExecutionResult result;
    result.total_tasks = plan.nodes.size();
    ctx.logger().info("ExecutionPlan 执行开始: " + plan.id);

    std::unique_ptr<concurrency::ThreadPool> fallback_pool;
    auto* pool = ctx.thread_pool();
    if (!pool) {
        fallback_pool = std::make_unique<concurrency::ThreadPool>();
        pool = fallback_pool.get();
    }

    Scheduler scheduler;
    std::unordered_map<std::string, TaskId> task_ids;
    std::unordered_map<TaskId, const compiler::PlanNode*> task_nodes;
    task_ids.reserve(plan.topological_order.size());
    task_nodes.reserve(plan.topological_order.size());

    TaskId next_id = 1;
    for (const auto& node_id : plan.topological_order) {
        task_ids.emplace(node_id, next_id);
        task_nodes.emplace(next_id, nodes.at(node_id));
        ++next_id;
    }
    for (const auto& node_id : plan.topological_order) {
        std::vector<TaskId> deps;
        for (const auto& dep_node_id : dependencies[node_id]) {
            deps.push_back(task_ids.at(dep_node_id));
        }
        scheduler.register_task(task_ids.at(node_id), deps);
    }

    std::atomic<int> running{0};
    std::atomic<std::size_t> succeeded{0};
    std::atomic<std::size_t> failed{0};
    std::atomic<std::size_t> cancelled{0};
    std::atomic<std::size_t> paused{0};
    std::atomic<std::size_t> skipped{0};
    std::atomic<std::size_t> skipped_resume{0};

    auto emit = [&](ExecutionEvent::Type type, TaskId id, std::string msg = "") {
        const auto node_it = task_nodes.find(id);
        const auto* node = node_it == task_nodes.end() ? nullptr : node_it->second;
        ExecutionEvent ev;
        ev.type = type;
        ev.task_id = id;
        ev.run_id = ctx.run_id();
        ev.graph_id = plan.graph_id;
        ev.plan_id = plan.id;
        if (node != nullptr) {
            ev.node_id = node->node_id;
            ev.manifest_node_id = node->manifest_node_id;
            ev.plugin_id = node->plugin_id;
            ev.adapter_id = node->adapter_id;
            ev.dataset_mapping_id = node->dataset_mapping_id;
            ev.node_name = node->manifest_node_id.empty() ? node->node_id : node->manifest_node_id;
            if (!node->outputs.empty()) {
                ev.schema_id = node->outputs.front().schema_id;
                ev.type_id = node->outputs.front().type_id;
            } else if (!node->inputs.empty()) {
                ev.schema_id = node->inputs.front().schema_id;
                ev.type_id = node->inputs.front().type_id;
            }
        }
        ev.message = std::move(msg);
        ev.timestamp = std::chrono::system_clock::now();
        ctx.emit_event(ev);
    };

    auto mark_paused_boundary = [&]() {
        if (!ctx.pause_requested()) return false;
        if (paused.load(std::memory_order_acquire) == 0) {
            const auto pending = scheduler.pending_count();
            paused.store(pending == 0 ? 1 : pending, std::memory_order_release);
            ctx.mark_paused(pause_checkpoint_id(ctx, plan.id));
            emit(ExecutionEvent::Type::kRunPaused, 0, ctx.pause_reason());
        }
        return true;
    };

    auto debug_boundary = [&](const compiler::PlanNode& node,
                              debug::DebugBoundaryKind kind,
                              bool cache_hit = false) {
        auto controller = ctx.debug_controller();
        if (!controller) return Status::Ok();
        debug::DebugBoundary boundary;
        boundary.kind = kind;
        boundary.asset_id = plan.language.root_asset_id;
        boundary.node_id = node.node_id;
        boundary.cache_hit = cache_hit;
        const auto captured = debug::capture_node_watches(node, kind, ctx, *controller);
        if (!captured.ok()) return captured;
        const auto status = controller->on_boundary(boundary);
        const auto debug_status = controller->status();
        trace::TraceEvent event;
        event.channel = trace::TraceChannel::kDebug;
        event.importance = trace::TraceImportance::kAuditCritical;
        event.name = "debug.boundary";
        event.node_id = node.node_id;
        event.attributes.emplace("boundary", std::string(debug::to_string(kind)));
        event.attributes.emplace("debug_session_id", debug_status.debug_session_id);
        event.attributes.emplace("breakpoint_id", debug_status.breakpoint_id);
        event.attributes.emplace("cache_hit", cache_hit ? "true" : "false");
        (void)ctx.record_trace_event(std::move(event));
        ctx.set_node_provenance_attribute(node.node_id, "debug.session_id",
                                          debug_status.debug_session_id);
        ctx.set_node_provenance_attribute(node.node_id, "debug.last_boundary",
                                          std::string(debug::to_string(kind)));
        ctx.set_node_provenance_attribute(node.node_id, "debug.breakpoint_hits",
                                          std::to_string(debug_status.breakpoint_hit_count));
        if (cache_hit) ctx.set_node_provenance_attribute(
            node.node_id, "debug.cache_hit_not_entered", "true");
        return status;
    };

    auto submit_ready = [&](TaskId id) {
        const auto* node = task_nodes.at(id);
        const bool skip_by_resume = ctx.should_skip_resume_completed_node(node->node_id);
        if (ctx.cancellation_token().is_cancelled()) {
            scheduler.mark_cancelled(id);
            return;
        }

        auto materialized = materialize_m13_inputs_for_node(
            *node,
            incoming_edges,
            ctx,
            contract_adapter_executor_registry_,
            AdapterMaterializationMode::kSkipAdapters);
        if (!materialized.ok()) {
            failed.fetch_add(1, std::memory_order_relaxed);
            emit(ExecutionEvent::Type::kTaskFailed, id, materialized.message());
            emit_runtime_contract_diagnostic(ctx, *node, materialized);
            scheduler.mark_completed(id, false);
            return;
        }
        const auto before_debug = debug_boundary(*node, debug::DebugBoundaryKind::kBeforeNode);
        if (!before_debug.ok()) {
            scheduler.mark_cancelled(id);
            return;
        }

        std::optional<cache::CacheKey> runtime_cache_key = ctx.cache_key_for_node(node->node_id);
        auto* runtime_cache_store = ctx.cache_store();
        if (runtime_cache_store != nullptr && !runtime_cache_key.has_value()) {
            auto built_key = build_runtime_node_cache_key(plan, *node, ctx);
            if (built_key.ok()) {
                runtime_cache_key = std::move(built_key).value();
                ctx.set_cache_key(node->node_id, *runtime_cache_key);
            } else {
                const auto status = built_key.status();
                emit_runtime_warning(ctx, "OO-RUNTIME-CACHE-KEY-001",
                                     status.message(),
                                     node->node_id,
                                     status.pin_id(),
                                     status.field_path(),
                                     "Runtime will execute the node without using cache for this task.");
            }
        }
        if (skip_by_resume) {
            if (runtime_cache_store == nullptr) {
                failed.fetch_add(1, std::memory_order_relaxed);
                emit(ExecutionEvent::Type::kTaskFailed, id, "resume checkpoint requires cache store");
                emit_runtime_diagnostic(ctx, "OO-RUNTIME-RESUME-001",
                                        "Resume completed node cannot be restored without a runtime cache store",
                                        node->node_id, {}, "resume.checkpoint",
                                        "Provide the same cache_root used by the paused run or run without resume.");
                scheduler.mark_completed(id, false);
                return;
            }
            if (!runtime_cache_key.has_value()) {
                failed.fetch_add(1, std::memory_order_relaxed);
                emit(ExecutionEvent::Type::kTaskFailed, id, "resume checkpoint cache key unavailable");
                emit_runtime_diagnostic(ctx, "OO-RUNTIME-RESUME-002",
                                        "Resume completed node cache key could not be built",
                                        node->node_id, {}, "resume.checkpoint",
                                        "Restore upstream completed nodes first or discard the checkpoint.");
                scheduler.mark_completed(id, false);
                return;
            }
            auto cached = runtime_cache_store->get(*runtime_cache_key);
            if (cached.ok()) {
                auto restored = restore_runtime_node_cache_entry(*node, cached.value(), ctx);
                if (restored.ok()) {
                    skipped_resume.fetch_add(1, std::memory_order_relaxed);
                    const auto checkpoint = ctx.resume_checkpoint();
                    emit(ExecutionEvent::Type::kTaskSkippedByResume,
                         id,
                         checkpoint.has_value() ? checkpoint->checkpoint_id : std::string{});
                    scheduler.mark_completed(id, true);
                    return;
                }
                failed.fetch_add(1, std::memory_order_relaxed);
                emit(ExecutionEvent::Type::kTaskFailed, id, restored.message());
                emit_runtime_warning(ctx, "OO-RUNTIME-RESUME-003",
                                     restored.message(),
                                     node->node_id,
                                     restored.pin_id(),
                                     restored.field_path(),
                                     "Resume requires a valid runtime cache entry for every skipped completed node.");
                scheduler.mark_completed(id, false);
                return;
            }
            const auto status = cached.status();
            failed.fetch_add(1, std::memory_order_relaxed);
            emit(ExecutionEvent::Type::kTaskFailed, id, status.message());
            emit_runtime_warning(ctx, "OO-RUNTIME-RESUME-004",
                                 status.message(),
                                 node->node_id,
                                 status.pin_id(),
                                 status.field_path(),
                                 "Resume requires a cache hit for every skipped completed node.");
            scheduler.mark_completed(id, false);
            return;
        }
        if (runtime_cache_key.has_value() && runtime_cache_store != nullptr) {
            auto cached = runtime_cache_store->get(*runtime_cache_key);
            if (cached.ok()) {
                auto restored = restore_runtime_node_cache_entry(*node, cached.value(), ctx);
                if (restored.ok()) {
                    skipped.fetch_add(1, std::memory_order_relaxed);
                    emit(ExecutionEvent::Type::kTaskSkippedByCache, id, runtime_cache_key->to_string());
                    (void)debug_boundary(*node, debug::DebugBoundaryKind::kAfterNode, true);
                    scheduler.mark_completed(id, true);
                    return;
                }
                emit_runtime_warning(ctx, "OO-RUNTIME-CACHE-RESTORE-001",
                                     restored.message(),
                                     node->node_id,
                                     restored.pin_id(),
                                     restored.field_path(),
                                     "Runtime will recompute the node and overwrite the invalid cache entry if execution succeeds.");
            } else {
                const auto status = cached.status();
                if (status.code() != ErrorCode::kFileNotFound) {
                    emit_runtime_warning(ctx, "OO-RUNTIME-CACHE-READ-001",
                                         status.message(),
                                         node->node_id,
                                         status.pin_id(),
                                         status.field_path(),
                                         "Runtime will recompute the node because the cache entry is unavailable.");
                }
            }
        }

        if (ctx.is_cached_node(node->node_id)) {
            skipped.fetch_add(1, std::memory_order_relaxed);
            emit(ExecutionEvent::Type::kTaskSkippedByCache, id);
            (void)debug_boundary(*node, debug::DebugBoundaryKind::kAfterNode, true);
            scheduler.mark_completed(id, true);
            return;
        }

        const bool runtime_control_node = is_runtime_control_node(*node, control_runtime_options_);
        const bool language_call_node =
            node->language.kind == blueprint::LanguageNodeKind::kCall ||
            node->language.kind == blueprint::LanguageNodeKind::kInterfaceCall;
        const NodeExecutor* node_executor = nullptr;
        if (!runtime_control_node && !language_call_node && node_executor_registry_ != nullptr) {
            node_executor = node_executor_registry_->find_executor(node->manifest_node_id);
        }
        if (language_call_node && blueprint_language_runtime_ == nullptr) {
            failed.fetch_add(1, std::memory_order_relaxed);
            emit(ExecutionEvent::Type::kTaskFailed, id, "missing Blueprint language runtime");
            scheduler.mark_completed(id, false);
            return;
        }
        if (!runtime_control_node && !language_call_node && node_executor == nullptr) {
            failed.fetch_add(1, std::memory_order_relaxed);
            emit(ExecutionEvent::Type::kTaskFailed, id, "missing node executor");
            emit_runtime_diagnostic(ctx, "OO-RUNTIME-EXECUTOR-001",
                                    "No executor registered for manifest node",
                                    node->node_id, {}, "nodes." + node->node_id + ".manifest_node_id",
                                    "Register a runtime executor for " + node->manifest_node_id + ".");
            scheduler.mark_completed(id, false);
            return;
        }

        emit(ExecutionEvent::Type::kTaskStarted, id);
        running.fetch_add(1, std::memory_order_release);
        const auto cache_key_for_write = runtime_cache_key;
        auto* cache_store_for_write = runtime_cache_store;
        const auto* registry_for_control = node_executor_registry_;
        const auto* control_options_for_node = control_runtime_options_;
        const auto* adapter_registry_for_node = contract_adapter_executor_registry_;
        auto* language_runtime_for_node = blueprint_language_runtime_;
        const bool submitted = pool->submit_detached(concurrency::TaskPriority::kNormal,
            [&, id, node, node_executor, runtime_control_node, cache_key_for_write,
             cache_store_for_write, registry_for_control, control_options_for_node,
             adapter_registry_for_node, language_call_node, language_runtime_for_node]() {
                bool ok = false;
                bool cancelled_status = false;
                std::string error_msg;
                std::optional<Status> contract_error;
                try {
                    auto adapter_status = materialize_m13_inputs_for_node(
                        *node,
                        incoming_edges,
                        ctx,
                        adapter_registry_for_node,
                        AdapterMaterializationMode::kExecuteAdapters);
                    if (!adapter_status.ok()) {
                        contract_error = adapter_status;
                        error_msg = adapter_status.message();
                    } else if (runtime_control_node) {
                        auto status = execute_runtime_control_node(*node,
                                                                   ctx,
                                                                   registry_for_control,
                                                                   control_options_for_node);
                        ok = status.ok();
                        cancelled_status = status.code() == ErrorCode::kCancelled;
                        if (!ok) error_msg = status.message();
                    } else if (language_call_node) {
                        std::map<std::string, RunContext::DataPayload> inputs;
                        for (const auto& pin : node->inputs) {
                            if (ctx.has_data(node->node_id, pin.pin_id,
                                             pin.schema_id, pin.type_id)) {
                                inputs[pin.pin_id] = ctx.get_data(
                                    node->node_id, pin.pin_id, pin.schema_id, pin.type_id);
                            }
                        }
                        auto invoked = language_runtime_for_node->invoke(
                            node->language.target_asset_id,
                            plan.language.root_asset_id + "/" + node->node_id,
                            std::move(inputs), ctx);
                        ok = invoked.ok();
                        if (!ok) {
                            contract_error = invoked.status();
                            error_msg = invoked.status().message();
                        } else {
                            ctx.set_node_provenance_attribute(
                                node->node_id, "language.frame_id",
                                invoked.value().frame_id);
                            ctx.set_node_provenance_attribute(
                                node->node_id, "language.state_digest",
                                invoked.value().state_digest);
                            for (const auto& pin : node->outputs) {
                                const auto value = invoked.value().outputs.find(pin.pin_id);
                                if (value != invoked.value().outputs.end()) {
                                    ctx.put_data(node->node_id, pin.pin_id,
                                                 pin.schema_id, pin.type_id, value->second);
                                }
                            }
                        }
                    } else {
                        (*node_executor)(*node, ctx);
                        ok = true;
                    }
                } catch (const std::exception& e) {
                    error_msg = e.what();
                } catch (...) {
                    error_msg = "unknown exception";
                }

                if (ok) {
                    if (cache_store_for_write != nullptr && cache_key_for_write.has_value()
                        && !node->outputs.empty()) {
                        auto entry = build_runtime_node_cache_entry(*node, ctx);
                        if (entry.ok()) {
                            auto status = cache_store_for_write->put(*cache_key_for_write, entry.value());
                            if (!status.ok()) {
                                emit_runtime_warning(ctx, "OO-RUNTIME-CACHE-WRITE-001",
                                                     status.message(),
                                                     node->node_id,
                                                     status.pin_id(),
                                                     status.field_path(),
                                                     "Execution result remains valid, but this node will not be reusable from cache until the write succeeds.");
                            }
                        } else {
                            const auto status = entry.status();
                            emit_runtime_warning(ctx, "OO-RUNTIME-CACHE-PACK-001",
                                                 status.message(),
                                                 node->node_id,
                                                 status.pin_id(),
                                                 status.field_path(),
                                                 "Execution result remains valid, but Runtime will not cache incomplete node outputs.");
                        }
                    }
                    succeeded.fetch_add(1, std::memory_order_relaxed);
                    emit(ExecutionEvent::Type::kTaskCompleted, id);
                } else if (cancelled_status) {
                    ctx.request_cancel();
                    cancelled.fetch_add(1, std::memory_order_relaxed);
                    emit(ExecutionEvent::Type::kTaskCancelled, id, error_msg);
                } else {
                    failed.fetch_add(1, std::memory_order_relaxed);
                    emit(ExecutionEvent::Type::kTaskFailed, id, error_msg);
                    if (contract_error.has_value()) {
                        emit_runtime_contract_diagnostic(ctx, *node, *contract_error);
                    } else if (!runtime_control_node) {
                        emit_runtime_diagnostic(ctx, "OO-RUNTIME-TASK-001",
                                                error_msg.empty() ? "node executor failed" : error_msg,
                                                node->node_id, {}, "nodes." + node->node_id,
                                                "Inspect the node executor and its canonical inputs.");
                    }
                }

                const auto after_debug = debug_boundary(
                    *node, debug::DebugBoundaryKind::kAfterNode);
                if (!after_debug.ok()) ctx.request_cancel();
                scheduler.mark_completed(id, ok);
                running.fetch_sub(1, std::memory_order_release);
            });
        if (!submitted) {
            failed.fetch_add(1, std::memory_order_relaxed);
            running.fetch_sub(1, std::memory_order_release);
            emit(ExecutionEvent::Type::kTaskFailed, id, "thread pool rejected task");
            scheduler.mark_completed(id, false);
        }
    };

    emit(ExecutionEvent::Type::kRunStarted, 0, plan.id);
    if (!mark_paused_boundary()) {
        auto initial = scheduler.take_ready_tasks();
        record_scheduler_batch_trace(ctx,
                                     initial.size(),
                                     scheduler.pending_count(),
                                     running.load(std::memory_order_acquire));
        for (auto id : initial) {
            if (ctx.pause_requested()) break;
            submit_ready(id);
        }
    }

    while (running.load(std::memory_order_acquire) > 0 || !scheduler.all_done()) {
        if (ctx.cancellation_token().is_cancelled()
            && running.load(std::memory_order_acquire) == 0) {
            emit(ExecutionEvent::Type::kRunCancelled, 0);
            break;
        }
        if (running.load(std::memory_order_acquire) == 0 && mark_paused_boundary()) {
            break;
        }

        auto batch = scheduler.take_ready_tasks();
        record_scheduler_batch_trace(ctx,
                                     batch.size(),
                                     scheduler.pending_count(),
                                     running.load(std::memory_order_acquire));
        for (auto id : batch) {
            if (ctx.pause_requested()) break;
            submit_ready(id);
        }

        auto cancel_batch = scheduler.take_cancelled_tasks();
        for (auto id : cancel_batch) {
            emit(ExecutionEvent::Type::kTaskCancelled, id);
        }
        cancelled.fetch_add(cancel_batch.size(), std::memory_order_relaxed);

        if (batch.empty() && cancel_batch.empty()
            && running.load(std::memory_order_acquire) > 0) {
            scheduler.wait_for_work(10);
        } else if (batch.empty() && cancel_batch.empty()
                   && scheduler.is_stranded(static_cast<std::size_t>(
                       running.load(std::memory_order_acquire)))) {
            const auto stranded = scheduler.pending_count();
            failed.fetch_add(stranded == 0 ? 1 : stranded, std::memory_order_relaxed);
            emit_runtime_diagnostic(ctx, "OO-RUNTIME-SCHEDULER-001",
                                    "Scheduler has pending tasks but no ready or running work",
                                    {}, {}, "topological_order",
                                    "Validate ExecutionPlan dependencies before runtime execution.");
            break;
        }
    }

    auto final_cancel = scheduler.take_cancelled_tasks();
    for (auto id : final_cancel) {
        emit(ExecutionEvent::Type::kTaskCancelled, id);
    }
    cancelled.fetch_add(final_cancel.size(), std::memory_order_relaxed);

    mark_paused_boundary();

    result.succeeded = succeeded.load();
    result.failed = failed.load();
    result.cancelled = cancelled.load();
    result.paused = paused.load();
    result.skipped_by_cache = skipped.load();
    result.skipped_by_resume = skipped_resume.load();
    result.all_succeeded = (result.failed == 0
                         && result.cancelled == 0
                         && result.paused == 0
                         && result.succeeded + result.skipped_by_cache
                                + result.skipped_by_resume == result.total_tasks);

    if (result.paused == 0) {
        emit(ExecutionEvent::Type::kRunCompleted, 0);
    }
    ctx.logger().info("ExecutionPlan 执行完成: " + plan.id);
    snapshot_session.write(result);
    return result;
}

}  // namespace runtime
}  // namespace openocean
