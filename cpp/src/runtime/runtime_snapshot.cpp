#include "openocean/identity/execution_identity.hpp"
#include "openocean/io/json.hpp"
/// @file dag_executor.cpp
/// @brief DAGExecutor — 完整 DAG 调度 + 缓存 + 事件链 + 失败传播。
///
/// P0 修复（第三轮审计）：
///   1. thread_pool 从 RunContext 获取（不再本地创建）。
///   2. 执行前检查 cache_store()，命中则 SkippedByCache。
///   3. 每个任务生命周期变更发出 ExecutionEvent（M06 provenance）。
///   4. 失败传播：上游失败 → 递归取消下游。
///   5. 取消分支：pending 任务也计入 result.cancelled。

#include <algorithm>
#include <cerrno>
#include <cstdint>
#include <map>
#include <memory>
#include <nlohmann/json.hpp>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string_view>
#include <tuple>
#include <unordered_set>
#include <utility>
#include <vector>

#include "openocean/artifact/artifact_transport.hpp"
#include "openocean/cache/fingerprint.hpp"
#include "openocean/contracts/domain_contract.hpp"
#include "openocean/diagnostics/diagnostic.hpp"
#include "openocean/provenance/provenance_writer.hpp"
#include "openocean/provenance/run_snapshot_comparator.hpp"
#include "openocean/runtime/dag_executor.hpp"
#include "openocean/runtime/run_context.hpp"
#include "openocean/versioning/version_lock.hpp"
#include "runtime_presentation.hpp"
#include "runtime_snapshot.hpp"

namespace openocean::runtime {
namespace detail {}
using namespace detail;
namespace detail {
static constexpr std::string_view kRuntimeSnapshotPayloadContentType = "application/octet-stream";
static constexpr std::string_view kRuntimeSnapshotDataRefContentType =
    "application/vnd.openocean.data-ref+json";
provenance::RunOutcome outcome_from_result(const ExecutionResult& result) noexcept {
    if (result.failed > 0) return provenance::RunOutcome::kFailed;
    if (result.cancelled > 0) return provenance::RunOutcome::kCancelled;
    if (result.paused > 0) return provenance::RunOutcome::kPaused;
    if (result.completed_with_recovery) return provenance::RunOutcome::kCompletedWithRecovery;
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
    const auto decoded = contracts::parse_contract_json(
        std::string_view(reinterpret_cast<const char*>(payload.data()), payload.size()));
    if (!decoded.ok() || !decoded.value().is_object()) return std::nullopt;
    const auto& parsed = decoded.value();
    const auto encoding_it = parsed.find("encoding");
    const auto path_it = parsed.find("path");
    if (encoding_it == parsed.end() || path_it == parsed.end() || !encoding_it->is_string() ||
        !path_it->is_string()) {
        return std::nullopt;
    }
    const auto encoding = encoding_it->get<std::string>();
    if (encoding.empty() || encoding == "json") return std::nullopt;
    auto path = path_it->get<std::string>();
    if (path.empty()) return std::nullopt;
    return path;
}

std::optional<artifact::ArtifactDescriptor> artifact_descriptor_from_payload(
    const RunContext::DataPayload& payload) {
    if (payload.empty()) return std::nullopt;
    const auto decoded = contracts::parse_contract_json(
        std::string_view(reinterpret_cast<const char*>(payload.data()), payload.size()));
    if (!decoded.ok() || !decoded.value().is_object()) return std::nullopt;
    const auto kind = decoded.value().find("kind");
    if (kind == decoded.value().end() || !kind->is_string() ||
        kind->get<std::string>() != artifact::kArtifactDescriptorKind)
        return std::nullopt;
    // The Storage decoder receives only JSON already checked for bytes, depth and keys.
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
        if (!key.empty()) record.attributes[key] = std::move(value);
    }
}

provenance::NodeExecutionRecord& node_record_for_plan_node(const compiler::ExecutionPlan& plan,
                                                           std::string_view node_id,
                                                           provenance::RunSnapshot& snapshot);

Status append_runtime_payload_digests(const compiler::ExecutionPlan& plan, RunContext& ctx,
                                      provenance::RunSnapshot& snapshot) {
    for (const auto& node : plan.nodes) {
        for (const auto& binding : ctx.data_input_bindings(node.node_id)) {
            if (!ctx.has_data(binding.source_node_id, binding.source_pin_id, binding.schema_id,
                              binding.source_type_id)) {
                continue;
            }
            const auto payload = ctx.get_data(binding.source_node_id, binding.source_pin_id,
                                              binding.schema_id, binding.source_type_id);
            provenance::InputDigest digest;
            digest.id =
                context_component_identity("snapshot_input", {node.node_id, binding.target_pin_id});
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
                merge_artifact_node_attributes(record, *descriptor,
                                               "artifact.input." + binding.target_pin_id);
            }
            snapshot.inputs.push_back(std::move(digest));
        }

        for (const auto& output : node.outputs) {
            if (output.kind != blueprint::PinKind::kData ||
                !ctx.has_data(node.node_id, output.pin_id, output.schema_id, output.type_id)) {
                continue;
            }
            const auto payload =
                ctx.get_data(node.node_id, output.pin_id, output.schema_id, output.type_id);
            provenance::OutputDigest digest;
            digest.id =
                context_component_identity("snapshot_output", {node.node_id, output.pin_id});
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
                merge_artifact_node_attributes(record, *descriptor,
                                               "artifact.output." + output.pin_id);
            } else if (auto artifact_uri = artifact_uri_from_data_ref_descriptor(payload);
                       artifact_uri.has_value()) {
                digest.content_type = std::string(kRuntimeSnapshotDataRefContentType);
                digest.artifact_uri = std::move(*artifact_uri);
            }
            if (digest.artifact_uri.empty()) {
                auto preview = persist_scalar_grid_preview(payload, ctx.run_snapshot_path());
                if (!preview.ok()) return preview.status();
                if (preview.value()) {
                    digest.artifact_uri = *preview.value();
                    digest.content_type = "application/vnd.openocean.scalar-grid+json";
                }
            }
            snapshot.outputs.push_back(std::move(digest));
        }
    }
    return Status::Ok();
}

provenance::NodeExecutionRecord& node_record_for_plan_node(const compiler::ExecutionPlan& plan,
                                                           std::string_view node_id,
                                                           provenance::RunSnapshot& snapshot) {
    auto node_it = std::find_if(snapshot.nodes.begin(), snapshot.nodes.end(),
                                [&](const auto& record) { return record.node_id == node_id; });
    if (node_it == snapshot.nodes.end()) {
        provenance::NodeExecutionRecord record;
        record.node_id = std::string(node_id);
        snapshot.nodes.push_back(std::move(record));
        node_it = std::prev(snapshot.nodes.end());
    }

    if (const auto plan_it =
            std::find_if(plan.nodes.begin(), plan.nodes.end(),
                         [&](const auto& node) { return node.node_id == node_id; });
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

void append_node_provenance_attributes(const compiler::ExecutionPlan& plan, RunContext& ctx,
                                       provenance::RunSnapshot& snapshot) {
    const auto all_attributes = ctx.all_node_provenance_attributes();
    std::size_t internal_node_count = 0;
    for (const auto& [node_id, attributes] : all_attributes) {
        if (attributes.empty()) continue;
        const auto plan_node =
            std::find_if(plan.nodes.begin(), plan.nodes.end(),
                         [&](const auto& candidate) { return candidate.node_id == node_id; });
        auto& record = node_record_for_plan_node(plan, node_id, snapshot);
        for (const auto& [key, value] : attributes) {
            if (!key.empty()) record.attributes[key] = value;
        }
        if (plan_node != plan.nodes.end()) continue;
        ++internal_node_count;
        record.attributes["language.internal"] = "true";
        const auto asset = attributes.find("language.asset_id");
        const auto source = attributes.find("language.source_node_id");
        if (asset == attributes.end() || source == attributes.end()) continue;
        const auto callable =
            std::find_if(plan.language.callables.begin(), plan.language.callables.end(),
                         [&](const auto& item) { return item.asset_id == asset->second; });
        if (callable == plan.language.callables.end()) continue;
        const auto definition =
            std::find_if(callable->nodes.begin(), callable->nodes.end(),
                         [&](const auto& item) { return item.node_id == source->second; });
        if (definition == callable->nodes.end()) continue;
        record.manifest_node_id = definition->manifest_node_id;
        record.plugin_id = definition->plugin_id;
        record.adapter_id = definition->adapter_id;
        record.dataset_mapping_id = definition->dataset_mapping_id;
        if (!definition->outputs.empty()) {
            record.schema_id = definition->outputs.front().schema_id;
            record.type_id = definition->outputs.front().type_id;
        } else if (!definition->inputs.empty()) {
            record.schema_id = definition->inputs.front().schema_id;
            record.type_id = definition->inputs.front().type_id;
        }
        auto locked =
            versioning::make_version_lock(*definition).to_snapshot_attributes("version_lock");
        record.attributes.insert(locked.begin(), locked.end());
        record.attributes["configuration_digest"] = definition->configuration_digest;
        auto control = control_provenance_attributes(definition->control);
        record.attributes.insert(control.begin(), control.end());
    }
    if (internal_node_count != 0U) {
        snapshot.attributes["language.internal_provenance_node_count"] =
            std::to_string(internal_node_count);
    }
}

void append_language_definition_attributes(const compiler::LanguageProgram& language,
                                           provenance::RunSnapshot& snapshot) {
    // Definitions are recorded once; node execution records carry distinct frame
    // identities. Index keys avoid interpreting user-controlled asset/node IDs.
    std::vector<const compiler::CompiledCallable*> callables;
    callables.reserve(language.callables.size());
    for (const auto& callable : language.callables) callables.push_back(&callable);
    std::sort(callables.begin(), callables.end(), [](const auto* lhs, const auto* rhs) {
        return std::tie(lhs->asset_id, lhs->asset_digest) <
               std::tie(rhs->asset_id, rhs->asset_digest);
    });
    for (std::size_t index = 0; index < callables.size(); ++index) {
        const auto& callable = *callables[index];
        const auto prefix = "language.callable." + std::to_string(index) + ".";
        snapshot.attributes[prefix + "asset_id"] = callable.asset_id;
        snapshot.attributes[prefix + "asset_digest"] = callable.asset_digest;
        snapshot.attributes[prefix + "signature_id"] = callable.signature.signature_id;
        snapshot.attributes[prefix + "signature_version"] =
            std::to_string(callable.signature.version);
        snapshot.attributes[prefix + "execution_model"] =
            std::string(blueprint::to_string(callable.execution_model));
        snapshot.attributes[prefix + "node_count"] = std::to_string(callable.nodes.size());
        snapshot.attributes[prefix + "max_call_depth"] = std::to_string(callable.max_call_depth);
        for (std::size_t node_index = 0; node_index < callable.nodes.size(); ++node_index) {
            const auto& node = callable.nodes[node_index];
            const auto node_prefix = prefix + "node." + std::to_string(node_index);
            auto attrs = versioning::make_version_lock(node).to_snapshot_attributes(node_prefix);
            snapshot.attributes.insert(attrs.begin(), attrs.end());
            snapshot.attributes[node_prefix + ".configuration_digest"] = node.configuration_digest;
            if (!node.language.target_asset_id.empty()) {
                snapshot.attributes[node_prefix + ".target_asset_id"] =
                    node.language.target_asset_id;
            }
        }
    }

    using PackageKey = std::tuple<std::string, std::string, std::string>;
    std::map<PackageKey, std::string> closure;
    for (const auto& site : language.composite_call_sites) {
        closure.try_emplace({site.plugin_id, site.plugin_version, site.package_digest}, "");
        for (const auto& dependency : site.dependencies) {
            closure[{dependency.plugin_id, dependency.plugin_version, dependency.package_digest}] =
                dependency.interface_hash;
        }
    }
    snapshot.attributes["language.dependency_closure.count"] = std::to_string(closure.size());
    std::size_t index = 0;
    for (const auto& [key, interface_hash] : closure) {
        const auto prefix = "language.dependency_closure." + std::to_string(index++) + ".";
        snapshot.attributes[prefix + "plugin_id"] = std::get<0>(key);
        snapshot.attributes[prefix + "plugin_version"] = std::get<1>(key);
        snapshot.attributes[prefix + "package_digest"] = std::get<2>(key);
        snapshot.attributes[prefix + "interface_hash"] = interface_hash;
    }
}

void append_language_frame_attributes(provenance::RunSnapshot& snapshot) {
    std::map<std::string, std::map<std::string, std::string>> frames;
    for (const auto& node : snapshot.nodes) {
        const auto frame = node.attributes.find("language.frame_id");
        if (frame == node.attributes.end() || frame->second.empty() ||
            !node.attributes.contains("language.asset_id"))
            continue;
        auto& attributes = frames[frame->second];
        for (const auto key :
             {"language.asset_id", "language.asset_digest", "language.parent_frame_id",
              "language.instance_path", "language.call_site_path"}) {
            const auto value = node.attributes.find(key);
            if (value != node.attributes.end()) attributes[key] = value->second;
        }
    }
    snapshot.attributes["language.frame.count"] = std::to_string(frames.size());
    std::size_t index = 0;
    for (const auto& [frame_id, attributes] : frames) {
        const auto prefix = "language.frame." + std::to_string(index++) + ".";
        snapshot.attributes[prefix + "frame_id"] = frame_id;
        for (const auto& [key, value] : attributes)
            snapshot.attributes[prefix + key.substr(9)] = value;
    }
}

void append_pause_checkpoint_attributes(const compiler::ExecutionPlan& plan, const RunContext& ctx,
                                        const ExecutionResult& result,
                                        provenance::RunSnapshot& snapshot) {
    if (result.paused == 0) return;

    std::vector<std::string> completed_nodes;
    completed_nodes.reserve(snapshot.nodes.size());
    for (const auto& record : snapshot.nodes) {
        // The outer checkpoint's completion set drives only this plan. Nested
        // continuations are restored from their own frame checkpoint records.
        if (std::none_of(plan.nodes.begin(), plan.nodes.end(),
                         [&](const auto& node) { return node.node_id == record.node_id; }))
            continue;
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
    snapshot.attributes["lifecycle.pause.reason"] =
        ctx.pause_reason().empty() ? "paused" : ctx.pause_reason();
    snapshot.attributes["checkpoint.id"] = pause_checkpoint_id(ctx, plan.id);
    snapshot.attributes["checkpoint.resumable"] = "true";
    const auto calls = ctx.language_checkpoints();
    if (!calls.empty())
        snapshot.attributes["checkpoint.language.json"] = nlohmann::json(calls).dump();
    snapshot.attributes["checkpoint.completed_count"] = std::to_string(completed_nodes.size());
    snapshot.attributes["checkpoint.pending_count"] = std::to_string(pending_nodes.size());
    snapshot.attributes["checkpoint.completed_nodes"] =
        join_sorted_node_ids(std::move(completed_nodes));
    snapshot.attributes["checkpoint.pending_nodes"] =
        join_sorted_node_ids(std::move(pending_nodes));
}

void append_resume_checkpoint_attributes(const RunContext& ctx, const ExecutionResult& result,
                                         provenance::RunSnapshot& snapshot) {
    const auto checkpoint = ctx.resume_checkpoint();
    if (!checkpoint.has_value()) return;

    snapshot.attributes["resume.enabled"] = "true";
    snapshot.attributes["resume.checkpoint_id"] = checkpoint->checkpoint_id;
    snapshot.attributes["resume.source_run_id"] = checkpoint->source_run_id;
    snapshot.attributes["resume.source_snapshot_path"] = checkpoint->source_snapshot_path;
    snapshot.attributes["resume.skipped_count"] = std::to_string(result.skipped_by_resume);
    snapshot.attributes["resume.completed_nodes"] =
        join_sorted_node_ids(checkpoint->completed_nodes);
    snapshot.attributes["resume.pending_nodes"] = join_sorted_node_ids(checkpoint->pending_nodes);
}

void append_plan_node_lifecycle_facts(const compiler::ExecutionPlan& plan,
                                      const ExecutionResult& result,
                                      provenance::RunSnapshot& snapshot) {
    for (const auto& node : plan.nodes) {
        auto& record = node_record_for_plan_node(plan, node.node_id, snapshot);
        if (record.completed || record.failed || record.cancelled || record.skipped_by_cache ||
            record.skipped_by_resume) {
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

class RuntimeSnapshotSession::Impl {
public:
    Impl(RunContext& ctx, const compiler::ExecutionPlan& plan)
        : ctx_(ctx), plan_(plan), enabled_(ctx.run_snapshot_enabled()) {
        if (!enabled_) return;

        if (const auto checkpoint = ctx_.resume_checkpoint();
            checkpoint && (checkpoint->nested_snapshot_records.has_value() ||
                           !checkpoint->nested_snapshot_records_json.empty())) {
            if (checkpoint->nested_snapshot_records &&
                !checkpoint->nested_snapshot_records_json.empty())
                throw std::invalid_argument(
                    "nested snapshot provenance has conflicting representations");
            auto legacy_records =
                checkpoint->nested_snapshot_records
                    ? nlohmann::json{}
                    : io::parse_json_or_throw(checkpoint->nested_snapshot_records_json);
            const auto& records = checkpoint->nested_snapshot_records
                                      ? *checkpoint->nested_snapshot_records
                                      : legacy_records;
            const auto valid_records = io::validate_json(records);
            if (!valid_records.ok()) throw std::invalid_argument(valid_records.message());
            if (!records.is_array() || records.size() > 65536U) {
                throw std::invalid_argument("nested snapshot provenance must be a bounded array");
            }
            std::unordered_set<std::string> ids;
            for (const auto& encoded : records) {
                if (!encoded.is_object() || !encoded.contains("node_id") ||
                    !encoded["node_id"].is_string() || !encoded.contains("attributes") ||
                    !encoded["attributes"].is_object()) {
                    throw std::invalid_argument("malformed nested snapshot provenance record");
                }
                auto record = encoded.get<provenance::NodeExecutionRecord>();
                if (encoded != nlohmann::json(record) || record.node_id.empty() ||
                    !ids.insert(record.node_id).second ||
                    !provenance::matches_nested_snapshot_source(plan_, record)) {
                    throw std::invalid_argument(
                        "nested snapshot provenance source is missing or duplicated");
                }
                record.attributes["resume.source_run_id"] = checkpoint->source_run_id;
                resumed_internal_records_.push_back(std::move(record));
            }
        }

        original_sink_ = ctx_.event_sink();
        builder_ = std::make_unique<provenance::RunSnapshotBuilder>(ctx_.run_id(), plan_.graph_id,
                                                                    plan_.id);
        builder_->set_workflow_name(ctx_.workflow_name());
        ctx_.set_event_sink([this](const ExecutionEvent& event) {
            if (builder_) builder_->record_event(event);
            if (original_sink_) original_sink_(event);
        });
    }

    Impl(const Impl&) = delete;
    Impl& operator=(const Impl&) = delete;

    ~Impl() {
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
        for (const auto& previous : resumed_internal_records_) {
            const auto current = std::find_if(
                snapshot.nodes.begin(), snapshot.nodes.end(),
                [&](const auto& record) { return record.node_id == previous.node_id; });
            if (current == snapshot.nodes.end()) {
                snapshot.nodes.push_back(previous);
                continue;
            }
            current->attributes.insert(previous.attributes.begin(), previous.attributes.end());
            current->started = current->started || previous.started;
            current->failed = current->failed || previous.failed;
            current->failure_handled = current->failure_handled || previous.failure_handled;
            current->completed = (current->completed || previous.completed) && !current->failed &&
                                 !current->cancelled;
            if (current->started_unix_millis == 0 ||
                (previous.started_unix_millis != 0 &&
                 previous.started_unix_millis < current->started_unix_millis)) {
                current->started_unix_millis = previous.started_unix_millis;
            }
            if (current->finished_unix_millis == 0)
                current->finished_unix_millis = previous.finished_unix_millis;
        }
        snapshot.metadata.workflow_name = ctx_.workflow_name();
        snapshot.attributes["plan_version"] = std::to_string(plan_.version);
        if (!plan_.language.empty()) {
            append_language_definition_attributes(plan_.language, snapshot);
            snapshot.attributes["language.root_asset_id"] = plan_.language.root_asset_id;
            snapshot.attributes["language.program_digest"] = plan_.language.digest;
            snapshot.attributes["language.callable_count"] =
                std::to_string(plan_.language.callables.size());
            snapshot.attributes["language.interface_binding_count"] =
                std::to_string(plan_.language.interface_bindings.size());
            snapshot.attributes["language.composite_call_site_count"] =
                std::to_string(plan_.language.composite_call_sites.size());
            for (const auto& site : plan_.language.composite_call_sites) {
                const auto prefix = "language.composite." + site.node_id + ".";
                snapshot.attributes[prefix + "plugin_id"] = site.plugin_id;
                snapshot.attributes[prefix + "plugin_version"] = site.plugin_version;
                snapshot.attributes[prefix + "package_digest"] = site.package_digest;
                snapshot.attributes[prefix + "root_asset_id"] = site.root_asset_id;
                snapshot.attributes[prefix + "dependency_lock_digest"] =
                    site.dependency_lock_digest;
                snapshot.attributes[prefix + "dependency.count"] =
                    std::to_string(site.dependencies.size());
                for (std::size_t index = 0; index < site.dependencies.size(); ++index) {
                    const auto dependency_prefix =
                        prefix + "dependency." + std::to_string(index) + ".";
                    const auto& dependency = site.dependencies[index];
                    snapshot.attributes[dependency_prefix + "plugin_id"] = dependency.plugin_id;
                    snapshot.attributes[dependency_prefix + "plugin_version"] =
                        dependency.plugin_version;
                    snapshot.attributes[dependency_prefix + "package_digest"] =
                        dependency.package_digest;
                    snapshot.attributes[dependency_prefix + "interface_hash"] =
                        dependency.interface_hash;
                }
                snapshot.attributes[prefix + "max_call_depth"] =
                    std::to_string(site.max_call_depth);
            }
        }
        if (const auto trace = ctx_.trace_summary(); trace.has_value()) {
            snapshot.attributes["trace.format_version"] = std::to_string(trace->format_version);
            snapshot.attributes["trace.path"] = trace->output_path.string();
            snapshot.attributes["trace.payload_digest"] = trace->payload_digest;
            snapshot.attributes["trace.event_count"] = std::to_string(trace->event_count);
            snapshot.attributes["trace.dropped_telemetry_events"] =
                std::to_string(trace->dropped_telemetry_events);
            snapshot.attributes["trace.rejected_critical_events"] =
                std::to_string(trace->rejected_critical_events);
        } else if (trace_status.is_error()) {
            snapshot.attributes["trace.error"] = trace_status.message();
        }
        if (!plan_.blueprint_digest.empty()) {
            snapshot.attributes["blueprint.format_version"] = "2";
            snapshot.attributes["blueprint.revision"] = std::to_string(plan_.blueprint_revision);
            snapshot.attributes["blueprint.execution_digest"] = plan_.blueprint_digest;
            snapshot.attributes["blueprint.content_digest"] =
                plan_.blueprint_authoring_digest.empty() ? plan_.blueprint_digest
                                                         : plan_.blueprint_authoring_digest;
        }
        auto plan_fingerprint = cache::fingerprint_execution_plan(plan_);
        if (plan_fingerprint.ok()) {
            snapshot.attributes["plan_digest"] = plan_fingerprint.value().to_hex();
        } else {
            auto status = plan_fingerprint.status();
            snapshot.attributes["plan_digest_error"] = status.message();
        }
        auto lock_attrs =
            versioning::make_version_locks(plan_).to_snapshot_attributes("version_lock");
        snapshot.attributes.insert(lock_attrs.begin(), lock_attrs.end());
        append_plan_control_attributes(plan_, snapshot);
        append_node_provenance_attributes(plan_, ctx_, snapshot);
        append_language_frame_attributes(snapshot);
        const auto payload_status = append_runtime_payload_digests(plan_, ctx_, snapshot);
        if (!payload_status.ok()) {
            ctx_.set_last_run_snapshot_status(payload_status);
            emit_snapshot_write_diagnostic(ctx_, payload_status);
            return;
        }
        append_pause_checkpoint_attributes(plan_, ctx_, result, snapshot);
        append_resume_checkpoint_attributes(ctx_, result, snapshot);
        append_plan_node_lifecycle_facts(plan_, result, snapshot);
        for (const auto& plan_node : plan_.nodes) {
            const auto snapshot_node = std::find_if(
                snapshot.nodes.begin(), snapshot.nodes.end(),
                [&](const auto& candidate) { return candidate.node_id == plan_node.node_id; });
            if (snapshot_node != snapshot.nodes.end() && !plan_node.configuration_digest.empty()) {
                snapshot_node->attributes["configuration_digest"] = plan_node.configuration_digest;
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
    std::vector<provenance::NodeExecutionRecord> resumed_internal_records_;
};

RuntimeSnapshotSession::RuntimeSnapshotSession(RunContext& ctx, const compiler::ExecutionPlan& plan)
    : impl_(std::make_unique<Impl>(ctx, plan)) {}
RuntimeSnapshotSession::~RuntimeSnapshotSession() = default;
void RuntimeSnapshotSession::write(const ExecutionResult& result) { impl_->write(result); }

}  // namespace detail

}  // namespace openocean::runtime
