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
#include "openocean/concurrency/thread_pool.hpp"
#include "openocean/cache/cache_store.hpp"
#include "openocean/cache/fingerprint.hpp"
#include "openocean/diagnostics/diagnostic.hpp"
#include "openocean/base/status.hpp"
#include "openocean/provenance/provenance_writer.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <filesystem>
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

provenance::RunOutcome outcome_from_result(const ExecutionResult& result) noexcept {
    if (result.failed > 0) return provenance::RunOutcome::kFailed;
    if (result.cancelled > 0) return provenance::RunOutcome::kCancelled;
    if (result.all_succeeded) return provenance::RunOutcome::kSucceeded;
    return provenance::RunOutcome::kUnknown;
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
            if (auto artifact_uri = artifact_uri_from_data_ref_descriptor(payload);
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
        if (const auto plan_it = std::find_if(plan.nodes.begin(), plan.nodes.end(),
                                              [&](const auto& node) {
                                                  return node.node_id == node_id;
                                              });
            plan_it != plan.nodes.end()) {
            record.manifest_node_id = plan_it->manifest_node_id;
            record.plugin_id = plan_it->plugin_id;
            record.adapter_id = plan_it->adapter_id;
            record.dataset_mapping_id = plan_it->dataset_mapping_id;
            if (!plan_it->outputs.empty()) {
                record.schema_id = plan_it->outputs.front().schema_id;
                record.type_id = plan_it->outputs.front().type_id;
            } else if (!plan_it->inputs.empty()) {
                record.schema_id = plan_it->inputs.front().schema_id;
                record.type_id = plan_it->inputs.front().type_id;
            }
        }
        snapshot.nodes.push_back(std::move(record));
        node_it = std::prev(snapshot.nodes.end());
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

        builder_->record_diagnostics(ctx_.diagnostic_sink());
        auto snapshot = builder_->finish(outcome_from_result(result));
        snapshot.metadata.workflow_name = ctx_.workflow_name();
        snapshot.attributes["plan_version"] = std::to_string(plan_.version);
        auto plan_fingerprint = cache::fingerprint_execution_plan(plan_);
        if (plan_fingerprint.ok()) {
            snapshot.attributes["plan_digest"] = plan_fingerprint.value().to_hex();
        } else {
            const auto status = plan_fingerprint.status();
            snapshot.attributes["plan_digest_error"] = status.message();
        }
        append_plan_control_attributes(plan_, snapshot);
        append_node_provenance_attributes(plan_, ctx_, snapshot);
        append_runtime_payload_digests(plan_, ctx_, snapshot);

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

Result<cache::CacheKey> build_runtime_node_cache_key(const compiler::ExecutionPlan& plan,
                                                     const compiler::PlanNode& node,
                                                     RunContext& ctx) {
    cache::FingerprintBuilder builder;
    builder.feed_param("runtime_cache.kind", "execution_plan_node_output");
    builder.feed_param("plan.graph_id", plan.graph_id);
    builder.feed_param("plan.version", static_cast<std::int64_t>(plan.version));
    builder.feed_param("node.node_id", node.node_id);
    builder.feed_param("node.manifest_node_id", node.manifest_node_id);
    builder.feed_param("node.plugin_id", node.plugin_id);
    builder.feed_schema_version("node.contract." + node.manifest_node_id,
                                static_cast<int>(node.contract_version));
    builder.feed_param("node.adapter_id", node.adapter_id);
    builder.feed_param("node.dataset_mapping_id", node.dataset_mapping_id);
    builder.feed_param("node.input_mode", node.input_mode);
    builder.feed_param("node.streaming_mode", node.streaming_mode);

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
        builder.feed_param(prefix + ".payload_size", static_cast<std::int64_t>(payload.size()));
        builder.feed_binary_blob(payload.data(), payload.size());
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

}  // namespace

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
    std::atomic<std::size_t> skipped{0};       // 缓存命中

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

    // --- 3. 提交就绪任务 ---
    auto submit_ready = [&](TaskId id) {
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
    auto initial = scheduler.take_ready_tasks();
    for (auto id : initial) {
        submit_ready(id);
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

        auto batch = scheduler.take_ready_tasks();
        for (auto id : batch) {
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
    result.succeeded         = succeeded.load();
    result.failed            = failed.load();
    result.cancelled         = cancelled.load();
    result.skipped_by_cache  = skipped.load();
    result.all_succeeded = (result.failed == 0
                         && result.cancelled == 0
                         && result.succeeded + result.skipped_by_cache == result.total_tasks);

    emit(ExecutionEvent::Type::kRunCompleted, 0);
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

    ctx.clear_data_input_bindings();
    ctx.clear_node_provenance_attributes();
    std::unordered_map<std::string, std::vector<std::string>> dependencies;
    std::unordered_map<std::string, std::vector<DataInputBinding>> data_bindings;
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
            binding.schema_id = edge.schema_id;
            binding.source_type_id = edge.from_type_id;
            binding.target_type_id = edge.to_type_id;
            data_bindings[edge.to_node_id].push_back(std::move(binding));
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
    std::atomic<std::size_t> skipped{0};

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

    auto submit_ready = [&](TaskId id) {
        const auto* node = task_nodes.at(id);
        if (ctx.cancellation_token().is_cancelled()) {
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
        if (runtime_cache_key.has_value() && runtime_cache_store != nullptr) {
            auto cached = runtime_cache_store->get(*runtime_cache_key);
            if (cached.ok()) {
                auto restored = restore_runtime_node_cache_entry(*node, cached.value(), ctx);
                if (restored.ok()) {
                    skipped.fetch_add(1, std::memory_order_relaxed);
                    emit(ExecutionEvent::Type::kTaskSkippedByCache, id, runtime_cache_key->to_string());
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
            scheduler.mark_completed(id, true);
            return;
        }

        const NodeExecutor* node_executor = nullptr;
        if (node_executor_registry_ != nullptr) {
            node_executor = node_executor_registry_->find_executor(node->manifest_node_id);
        }
        if (node_executor == nullptr) {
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
        const bool submitted = pool->submit_detached(concurrency::TaskPriority::kNormal,
            [&, id, node, node_executor, cache_key_for_write, cache_store_for_write]() {
                bool ok = false;
                std::string error_msg;
                try {
                    (*node_executor)(*node, ctx);
                    ok = true;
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
                } else {
                    failed.fetch_add(1, std::memory_order_relaxed);
                    emit(ExecutionEvent::Type::kTaskFailed, id, error_msg);
                    emit_runtime_diagnostic(ctx, "OO-RUNTIME-TASK-001",
                                            error_msg.empty() ? "node executor failed" : error_msg,
                                            node->node_id, {}, "nodes." + node->node_id,
                                            "Inspect the node executor and its canonical inputs.");
                }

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
    for (auto id : scheduler.take_ready_tasks()) {
        submit_ready(id);
    }

    while (running.load(std::memory_order_acquire) > 0 || !scheduler.all_done()) {
        if (ctx.cancellation_token().is_cancelled()
            && running.load(std::memory_order_acquire) == 0) {
            emit(ExecutionEvent::Type::kRunCancelled, 0);
            break;
        }

        auto batch = scheduler.take_ready_tasks();
        for (auto id : batch) {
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
                   && running.load(std::memory_order_acquire) == 0
                   && !scheduler.all_done()) {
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

    result.succeeded = succeeded.load();
    result.failed = failed.load();
    result.cancelled = cancelled.load();
    result.skipped_by_cache = skipped.load();
    result.all_succeeded = (result.failed == 0
                         && result.cancelled == 0
                         && result.succeeded + result.skipped_by_cache == result.total_tasks);

    emit(ExecutionEvent::Type::kRunCompleted, 0);
    ctx.logger().info("ExecutionPlan 执行完成: " + plan.id);
    snapshot_session.write(result);
    return result;
}

}  // namespace runtime
}  // namespace openocean
