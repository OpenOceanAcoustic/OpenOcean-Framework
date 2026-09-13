#include "openocean/identity/execution_identity.hpp"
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
#include <array>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <functional>
#include <limits>
#include <map>
#include <memory>
#include <nlohmann/json.hpp>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string_view>
#include <thread>
#include <tuple>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "openocean/artifact/artifact_transport.hpp"
#include "openocean/base/status.hpp"
#include "openocean/cache/cache_store.hpp"
#include "openocean/cache/fingerprint.hpp"
#include "openocean/concurrency/thread_pool.hpp"
#include "openocean/debug/watch_capture.hpp"
#include "openocean/diagnostics/diagnostic.hpp"
#include "openocean/provenance/provenance_writer.hpp"
#include "openocean/provenance/run_snapshot_comparator.hpp"
#include "openocean/runtime/blueprint_language_runtime.hpp"
#include "openocean/runtime/dag_executor.hpp"
#include "openocean/runtime/run_context.hpp"
#include "openocean/runtime/scheduler.hpp"
#include "openocean/versioning/version_lock.hpp"

#include "runtime_cache.hpp"

namespace openocean::runtime {
namespace detail {}
using namespace detail;
namespace detail {
static constexpr std::string_view kRuntimeNodeCacheContentType =
    "application/vnd.openocean.runtime-node-cache.v1";
static constexpr std::uint32_t kRuntimeNodeCacheSchemaVersion = 2;
static constexpr std::array<std::uint8_t, 4> kRuntimeNodeCacheMagic = {'O', 'O', 'N', '1'};
void append_u64_le(std::vector<std::uint8_t>& out, std::uint64_t value) {
    for (int i = 0; i < 8; ++i) {
        out.push_back(static_cast<std::uint8_t>((value >> (i * 8)) & 0xFF));
    }
}

bool read_u64_le(const std::vector<std::uint8_t>& bytes, std::size_t& offset,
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

bool read_string(const std::vector<std::uint8_t>& bytes, std::size_t& offset, std::string& value) {
    std::uint64_t size = 0;
    if (!read_u64_le(bytes, offset, size)) return false;
    if (size > bytes.size() - offset) return false;
    value.assign(reinterpret_cast<const char*>(bytes.data() + offset),
                 static_cast<std::size_t>(size));
    offset += static_cast<std::size_t>(size);
    return true;
}

bool read_payload(const std::vector<std::uint8_t>& bytes, std::size_t& offset,
                  RunContext::DataPayload& value) {
    std::uint64_t size = 0;
    if (!read_u64_le(bytes, offset, size)) return false;
    if (size > bytes.size() - offset) return false;
    value.assign(
        bytes.begin() + static_cast<std::ptrdiff_t>(offset),
        bytes.begin() + static_cast<std::ptrdiff_t>(offset + static_cast<std::size_t>(size)));
    offset += static_cast<std::size_t>(size);
    return true;
}

std::vector<compiler::PlanPinContract> sorted_pins(std::vector<compiler::PlanPinContract> pins) {
    std::sort(pins.begin(), pins.end(),
              [](const auto& lhs, const auto& rhs) { return lhs.pin_id < rhs.pin_id; });
    return pins;
}

std::vector<DataInputBinding> sorted_bindings(std::vector<DataInputBinding> bindings) {
    std::sort(bindings.begin(), bindings.end(), [](const auto& lhs, const auto& rhs) {
        return std::tie(lhs.target_pin_id, lhs.source_node_id, lhs.source_pin_id, lhs.schema_id,
                        lhs.source_type_id, lhs.target_type_id) <
               std::tie(rhs.target_pin_id, rhs.source_node_id, rhs.source_pin_id, rhs.schema_id,
                        rhs.source_type_id, rhs.target_type_id);
    });
    return bindings;
}

void feed_pin_contract(cache::FingerprintBuilder& builder, const std::string& prefix,
                       const compiler::PlanPinContract& pin) {
    builder.feed_param(prefix + ".pin_id", pin.pin_id);
    builder.feed_param(prefix + ".schema_id", pin.schema_id);
    builder.feed_schema_version(prefix + "." + pin.schema_id,
                                static_cast<int>(pin.contract_version));
    builder.feed_param(prefix + ".type_id", pin.type_id);
    builder.feed_param(prefix + ".adapter_id", pin.adapter_id);
    builder.feed_param(prefix + ".dataset_mapping_id", pin.dataset_mapping_id);
}

void feed_runtime_field_binding(cache::FingerprintBuilder& builder, const std::string& prefix,
                                const contracts::FieldBinding& binding) {
    builder.feed_param(prefix + ".target_field", binding.target_field);
    builder.feed_param(prefix + ".source.type",
                       std::string(contracts::to_string(binding.source.type)));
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

void feed_runtime_connection_contract(cache::FingerprintBuilder& builder, const std::string& prefix,
                                      const compiler::PlanConnectionContract& connection) {
    builder.feed_param(prefix + ".resolution",
                       std::string(compiler::to_string(connection.resolution)));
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
        feed_runtime_field_binding(builder, prefix + ".field_bindings." + std::to_string(i),
                                   connection.field_bindings[i]);
    }
}

Status feed_runtime_payload_cache_facts(cache::FingerprintBuilder& builder,
                                        const std::string& prefix,
                                        const RunContext::DataPayload& payload) {
    if (artifact::is_artifact_descriptor_payload(payload)) {
        auto descriptor = artifact::artifact_descriptor_from_payload(payload);
        if (descriptor.is_error()) return descriptor.status();
        artifact::feed_artifact_cache_facts(builder, prefix + ".artifact", descriptor.value());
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
    builder.feed_param("plan.execution_model",
                       std::string(blueprint::to_string(plan.execution_model)));
    builder.feed_param("plan.context_schema_version",
                       static_cast<std::int64_t>(plan.context_schema_version));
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
    versioning::feed_version_lock(builder, "version_lock.node",
                                  versioning::make_version_lock(node));
    builder.feed_param("node.input_mode", node.input_mode);
    builder.feed_param("node.streaming_mode", node.streaming_mode);
    builder.feed_param("node.activation_mode",
                       std::string(blueprint::to_string(node.activation_mode)));
    if (!node.control.empty()) {
        builder.feed_param("node.control.kind",
                           std::string(blueprint::to_string(node.control.kind)));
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
        if (!ctx.has_data(binding.source_node_id, binding.source_pin_id, binding.schema_id,
                          binding.source_type_id)) {
            return Result<cache::CacheKey>::Error(Status::Error(
                ErrorCode::kMissingDependency,
                "Cannot build cache key before upstream payload is available", "runtime",
                node.node_id, binding.target_pin_id,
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
        feed_runtime_connection_contract(builder, "connections." + edge.edge_id, edge.connection);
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
    auto outputs = sorted_pins(node.outputs);
    outputs.erase(
        std::remove_if(outputs.begin(), outputs.end(),
                       [](const auto& pin) { return pin.kind != blueprint::PinKind::kData; }),
        outputs.end());
    if (outputs.empty()) {
        return Result<cache::CacheEntry>::Error(Status::Error(
            ErrorCode::kCacheError, "Node has no declared outputs to cache", "runtime",
            node.node_id, {}, "nodes." + node.node_id + ".outputs",
            "Only nodes with declared output contracts are written to runtime cache."));
    }

    std::vector<std::uint8_t> bytes;
    bytes.insert(bytes.end(), kRuntimeNodeCacheMagic.begin(), kRuntimeNodeCacheMagic.end());
    append_u64_le(bytes, static_cast<std::uint64_t>(outputs.size()));
    for (const auto& output : outputs) {
        if (!ctx.has_data(node.node_id, output.pin_id, output.schema_id, output.type_id)) {
            return Result<cache::CacheEntry>::Error(Status::Error(
                ErrorCode::kCacheError,
                "Node executor succeeded but did not publish a declared output", "runtime",
                node.node_id, output.pin_id, "nodes." + node.node_id + ".outputs." + output.pin_id,
                "Publish every declared output before the executor returns success."));
        }
        const auto payload =
            ctx.get_data(node.node_id, output.pin_id, output.schema_id, output.type_id);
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
                                        const cache::CacheEntry& entry, RunContext& ctx) {
    if (entry.content_type != kRuntimeNodeCacheContentType) {
        return Status::Error(ErrorCode::kCacheCorrupt, "Runtime node cache content_type mismatch",
                             "runtime", node.node_id, {}, "cache.content_type",
                             "Discard this entry and recompute the node.");
    }
    if (entry.schema_version != 1U && entry.schema_version != kRuntimeNodeCacheSchemaVersion) {
        return Status::Error(
            ErrorCode::kCacheCorrupt, "Runtime node cache schema_version mismatch", "runtime",
            node.node_id, {}, "cache.schema_version",
            "Discard this entry and rebuild it with the current runtime cache schema.");
    }
    if (entry.data.size() < kRuntimeNodeCacheMagic.size() ||
        !std::equal(kRuntimeNodeCacheMagic.begin(), kRuntimeNodeCacheMagic.end(),
                    entry.data.begin())) {
        return Status::Error(ErrorCode::kCacheCorrupt, "Runtime node cache payload magic mismatch",
                             "runtime", node.node_id, {}, "cache.data.magic",
                             "Discard this entry and recompute the node.");
    }

    std::size_t offset = kRuntimeNodeCacheMagic.size();
    std::uint64_t output_count = 0;
    if (!read_u64_le(entry.data, offset, output_count)) {
        return Status::Error(ErrorCode::kCacheCorrupt, "Runtime node cache payload is truncated",
                             "runtime", node.node_id, {}, "cache.data.output_count",
                             "Discard this entry and recompute the node.");
    }
    if (output_count != node.outputs.size()) {
        return Status::Error(ErrorCode::kCacheCorrupt,
                             "Runtime node cache output count does not match node contract",
                             "runtime", node.node_id, {}, "cache.data.output_count",
                             "Discard this entry and recompute the node.");
    }

    std::unordered_map<std::string, compiler::PlanPinContract> outputs;
    outputs.reserve(node.outputs.size());
    for (const auto& output : node.outputs) outputs.emplace(output.pin_id, output);

    std::unordered_set<std::string> seen;
    std::vector<std::tuple<std::string, std::string, std::string, RunContext::DataPayload>>
        restored;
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
                                 "Runtime node cache output record is truncated", "runtime",
                                 node.node_id, pin_id, "cache.data.outputs",
                                 "Discard this entry and recompute the node.");
        }
        const auto it = outputs.find(pin_id);
        if (it == outputs.end() || !seen.insert(pin_id).second ||
            it->second.schema_id != schema_id || it->second.type_id != type_id ||
            it->second.contract_version != contract_version) {
            return Status::Error(ErrorCode::kCacheCorrupt,
                                 "Runtime node cache output contract does not match current node",
                                 "runtime", node.node_id, pin_id, "cache.data.outputs." + pin_id,
                                 "Discard this entry and recompute the node.");
        }
        restored.emplace_back(std::move(pin_id), std::move(schema_id), std::move(type_id),
                              std::move(payload));
    }
    std::map<std::string, std::string> provenance_attributes;
    if (entry.schema_version >= 2U) {
        std::uint64_t attribute_count = 0;
        if (!read_u64_le(entry.data, offset, attribute_count)) {
            return Status::Error(ErrorCode::kCacheCorrupt,
                                 "Runtime node cache provenance attributes are truncated",
                                 "runtime", node.node_id, {}, "cache.data.attributes",
                                 "Discard this entry and recompute the node.");
        }
        for (std::uint64_t index = 0; index < attribute_count; ++index) {
            std::string key;
            std::string value;
            if (!read_string(entry.data, offset, key) || !read_string(entry.data, offset, value) ||
                key.empty()) {
                return Status::Error(ErrorCode::kCacheCorrupt,
                                     "Runtime node cache provenance attribute is invalid",
                                     "runtime", node.node_id, {}, "cache.data.attributes",
                                     "Discard this entry and recompute the node.");
            }
            provenance_attributes[std::move(key)] = std::move(value);
        }
    }
    if (offset != entry.data.size()) {
        return Status::Error(
            ErrorCode::kCacheCorrupt, "Runtime node cache payload has trailing bytes", "runtime",
            node.node_id, {}, "cache.data", "Discard this entry and recompute the node.");
    }

    for (auto& [pin_id, schema_id, type_id, payload] : restored) {
        ctx.put_data(node.node_id, pin_id, schema_id, type_id, std::move(payload));
    }
    ctx.merge_node_provenance_attributes(node.node_id, std::move(provenance_attributes));
    return Status::Ok();
}


}  // namespace detail

}  // namespace openocean::runtime
