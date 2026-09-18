#include "openocean/runtime/node_activation_engine.hpp"

#include <algorithm>
#include <exception>
#include <map>
#include <nlohmann/json.hpp>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "openocean/cache/cache_store.hpp"
#include "openocean/cache/fingerprint.hpp"
#include "openocean/debug/watch_capture.hpp"
#include "openocean/diagnostics/diagnostic.hpp"
#include "openocean/hashing/sha256.hpp"
#include "openocean/io/json.hpp"
#include "openocean/runtime/blueprint_language_runtime.hpp"
#include "openocean/runtime/dag_executor.hpp"
#include "openocean/runtime/run_context.hpp"
#include "openocean/trace/trace_recorder.hpp"
#include "openocean/versioning/version_lock.hpp"
#include "openocean/wire/stable_abi.hpp"
#include "runtime_cache.hpp"
#include "runtime_input_binding.hpp"

namespace openocean::runtime {
namespace {

constexpr std::string_view kHybridNodeCacheContentType =
    "application/vnd.openocean.hybrid-node-cache.v1+json";
constexpr std::size_t kMaxHybridNodeCacheBytes = std::size_t{64} * 1024U * 1024U;

bool cache_eligible(const compiler::PlanNode& node) noexcept {
    return node.activation_mode == blueprint::NodeActivationMode::kPureData &&
           node.execution.deterministic && !node.execution.stateful &&
           node.execution.cache_policy != simulation::StateCachePolicy::kDisabled;
}

std::vector<compiler::PlanPinContract> sorted_data_pins(
    const std::vector<compiler::PlanPinContract>& pins) {
    std::vector<compiler::PlanPinContract> result;
    std::copy_if(pins.begin(), pins.end(), std::back_inserter(result),
                 [](const auto& pin) { return pin.kind == blueprint::PinKind::kData; });
    std::sort(result.begin(), result.end(),
              [](const auto& lhs, const auto& rhs) { return lhs.pin_id < rhs.pin_id; });
    return result;
}

Result<cache::CacheKey> build_hybrid_cache_key(const compiler::ExecutionPlan& plan,
                                               const compiler::PlanNode& node,
                                               const RunContext& values) {
    cache::FingerprintBuilder builder;
    builder.feed_param("runtime_cache.kind", "hybrid_pure_node_output.v1");
    builder.feed_param("plan.graph_id", plan.graph_id);
    builder.feed_param("plan.version", static_cast<std::int64_t>(plan.version));
    builder.feed_param("plan.blueprint_digest", plan.blueprint_digest);
    builder.feed_param("plan.context_schema_version",
                       static_cast<std::int64_t>(plan.context_schema_version));
    builder.feed_param("plan.language_digest", plan.language.digest);
    builder.feed_param("node.node_id", node.node_id);
    builder.feed_param("node.manifest_node_id", node.manifest_node_id);
    builder.feed_param("node.configuration_digest", node.configuration_digest);
    builder.feed_param("node.plugin_id", node.plugin_id);
    builder.feed_param("node.plugin_version", node.plugin_version);
    builder.feed_param("node.abi_version", node.abi_version);
    builder.feed_param("node.adapter_id", node.adapter_id);
    builder.feed_param("node.adapter_version", node.adapter_version);
    builder.feed_param("node.dataset_mapping_id", node.dataset_mapping_id);
    builder.feed_param("node.activation_mode",
                       std::string(blueprint::to_string(node.activation_mode)));
    builder.feed_param("node.execution.mode",
                       std::string(simulation::to_string(node.execution.mode)));
    builder.feed_param("node.execution.deterministic",
                       static_cast<std::int64_t>(node.execution.deterministic ? 1 : 0));
    builder.feed_param("node.language.kind", std::string(blueprint::to_string(node.language.kind)));
    builder.feed_param("node.language.target_asset_id", node.language.target_asset_id);
    versioning::feed_version_lock(builder, "version_lock.node",
                                  versioning::make_version_lock(node));

    for (const auto& input : sorted_data_pins(node.inputs)) {
        const auto prefix = "inputs." + input.pin_id;
        builder.feed_param(prefix + ".schema_id", input.schema_id);
        if (!input.contract_schema_json.empty())
            builder.feed_param(prefix + ".contract_schema_json", input.contract_schema_json);
        builder.feed_param(prefix + ".type_id", input.type_id);
        builder.feed_param(prefix + ".contract_version",
                           static_cast<std::int64_t>(input.contract_version));
        const bool present =
            values.has_data(node.node_id, input.pin_id, input.schema_id, input.type_id);
        builder.feed_param(prefix + ".present", static_cast<std::int64_t>(present ? 1 : 0));
        if (present) {
            const auto payload =
                values.get_data(node.node_id, input.pin_id, input.schema_id, input.type_id);
            builder.feed_param(prefix + ".bytes", static_cast<std::int64_t>(payload.size()));
            if (!payload.empty()) builder.feed_binary_blob(payload.data(), payload.size());
        }
    }
    for (const auto& output : sorted_data_pins(node.outputs)) {
        const auto prefix = "outputs." + output.pin_id;
        builder.feed_param(prefix + ".schema_id", output.schema_id);
        if (!output.contract_schema_json.empty())
            builder.feed_param(prefix + ".contract_schema_json", output.contract_schema_json);
        builder.feed_param(prefix + ".type_id", output.type_id);
        builder.feed_param(prefix + ".contract_version",
                           static_cast<std::int64_t>(output.contract_version));
    }
    for (const auto& edge : plan.edges) {
        if (edge.kind != blueprint::EdgeKind::kData || edge.to_node_id != node.node_id) continue;
        nlohmann::json connection = edge.connection;
        auto status = builder.feed_json("connections." + edge.edge_id, connection);
        if (!status.ok()) return Result<cache::CacheKey>::Error(status);
    }
    auto fingerprint = builder.finalize_checked();
    if (!fingerprint.ok()) return Result<cache::CacheKey>::Error(fingerprint.status());
    return Result<cache::CacheKey>::Ok(cache::CacheKey{
        fingerprint.value().digest,
        node.node_id,
        node.plugin_id + "@" + node.plugin_version,
    });
}

Result<cache::CacheEntry> build_hybrid_cache_entry(const compiler::PlanNode& node,
                                                   const RunContext& values) {
    nlohmann::ordered_json json{
        {"format", "openocean.hybrid_pure_node_cache"},
        {"version", 1},
        {"outputs", nlohmann::ordered_json::array()},
    };
    const auto outputs = sorted_data_pins(node.outputs);
    if (outputs.empty()) {
        return Result<cache::CacheEntry>::Error(
            Status::Error(ErrorCode::kCacheError, "Pure node has no data output to cache"));
    }
    for (const auto& output : outputs) {
        if (!values.has_data(node.node_id, output.pin_id, output.schema_id, output.type_id)) {
            return Result<cache::CacheEntry>::Error(Status::Error(
                ErrorCode::kCacheError, "Pure node did not publish every declared data output"));
        }
        const auto payload =
            values.get_data(node.node_id, output.pin_id, output.schema_id, output.type_id);
        json["outputs"].push_back({
            {"pin_id", output.pin_id},
            {"schema_id", output.schema_id},
            {"type_id", output.type_id},
            {"contract_version", output.contract_version},
            {"bytes", payload.size()},
            {"base64", wire::base64_encode(payload)},
        });
    }
    const auto text = json.dump();
    if (text.size() > kMaxHybridNodeCacheBytes) {
        return Result<cache::CacheEntry>::Error(Status::Error(
            ErrorCode::kResourceExhausted, "Hybrid pure-node cache entry exceeds 64 MiB"));
    }
    cache::CacheEntry entry;
    entry.data.assign(text.begin(), text.end());
    entry.content_type = std::string(kHybridNodeCacheContentType);
    entry.producer = "hybrid:" + node.manifest_node_id + ":" + node.node_id;
    entry.schema_version = 1;
    return Result<cache::CacheEntry>::Ok(std::move(entry));
}

Status restore_hybrid_cache_entry(const compiler::PlanNode& node, const cache::CacheEntry& entry,
                                  RunContext& values) noexcept {
    if (entry.content_type != kHybridNodeCacheContentType || entry.schema_version != 1U ||
        entry.data.empty() || entry.data.size() > kMaxHybridNodeCacheBytes) {
        return Status::Error(ErrorCode::kCacheCorrupt,
                             "Hybrid pure-node cache envelope is invalid");
    }
    try {
        const auto json = io::parse_json_or_throw(
            std::string_view(reinterpret_cast<const char*>(entry.data.data()), entry.data.size()));
        if (json.value("format", "") != "openocean.hybrid_pure_node_cache" ||
            json.value("version", 0) != 1 || !json.contains("outputs") ||
            !json["outputs"].is_array()) {
            return Status::Error(ErrorCode::kCacheCorrupt,
                                 "Hybrid pure-node cache payload contract is invalid");
        }
        const auto outputs = sorted_data_pins(node.outputs);
        if (json["outputs"].size() != outputs.size()) {
            return Status::Error(ErrorCode::kCacheCorrupt,
                                 "Hybrid cache output count does not match node contract");
        }
        std::map<std::string, compiler::PlanPinContract> contracts;
        for (const auto& output : outputs) contracts.emplace(output.pin_id, output);
        std::set<std::string> seen;
        for (const auto& item : json["outputs"]) {
            const auto pin_id = item.value("pin_id", "");
            const auto found = contracts.find(pin_id);
            if (found == contracts.end() || !seen.insert(pin_id).second ||
                item.value("schema_id", "") != found->second.schema_id ||
                item.value("type_id", "") != found->second.type_id ||
                item.value("contract_version", std::uint32_t{0}) !=
                    found->second.contract_version) {
                return Status::Error(ErrorCode::kCacheCorrupt,
                                     "Hybrid cache output contract does not match node");
            }
            auto decoded = wire::base64_decode(item.value("base64", ""));
            if (!decoded.ok() || decoded.value().size() != item.value("bytes", std::size_t{0})) {
                return Status::Error(ErrorCode::kCacheCorrupt,
                                     "Hybrid cache output bytes are invalid");
            }
            values.put_data(node.node_id, pin_id, found->second.schema_id, found->second.type_id,
                            std::move(decoded).value());
        }
        return Status::Ok();
    } catch (const std::exception&) {
        return Status::Error(ErrorCode::kCacheCorrupt, "Hybrid pure-node cache JSON is invalid");
    }
}

void emit_cache_warning(RunContext& context, const compiler::PlanNode& node, std::string code,
                        const Status& status) {
    auto diagnostic = diagnostics::Diagnostic::warning(std::move(code), status.message());
    diagnostic.run_id = context.run_id();
    diagnostic.node_id = node.node_id;
    diagnostic.suggestion = "Runtime recomputed the pure node without trusting this cache entry.";
    context.diagnostic_sink().emit(std::move(diagnostic));
}

void copy_if_present(const RunContext& source, const ContextAddress& address, RunContext& target,
                     const std::string& node_id, const std::string& pin_id,
                     const std::string& schema_id, const std::string& type_id) {
    std::optional<ContextAddress> cursor = address;
    while (cursor.has_value()) {
        if (source.has_data(*cursor, node_id, pin_id, schema_id, type_id)) {
            const Endpoint endpoint{contracts::NodeId(node_id), contracts::PinId(pin_id)};
            auto status = target.import_data(
                source,
                DataAddress{*cursor, endpoint, contracts::SchemaId(schema_id),
                            contracts::TypeId(type_id)},
                DataAddress{ContextAddress::root(), endpoint, contracts::SchemaId(schema_id),
                            contracts::TypeId(type_id)});
            if (!status.ok()) throw std::runtime_error(status.message());
            return;
        }
        cursor = cursor->parent();
    }
}

void copy_activation_inputs(const compiler::ExecutionPlan& plan, const compiler::PlanNode& node,
                            const RunContext& parent, const ContextAddress& address,
                            RunContext& child) {
    if (const auto payload = parent.fixed_node_payload(node.node_id))
        child.set_fixed_node_payload(node.node_id, *payload);
    for (const auto& input : node.inputs) {
        if (input.kind != blueprint::PinKind::kData) continue;
        copy_if_present(parent, address, child, node.node_id, input.pin_id, input.schema_id,
                        input.type_id);
    }

    std::vector<DataInputBinding> bindings;
    for (const auto& edge : plan.edges) {
        if (edge.kind != blueprint::EdgeKind::kData || edge.to_node_id != node.node_id) {
            continue;
        }
        const auto& upstream_schema = edge.connection.upstream_schema_id.empty()
                                          ? edge.schema_id
                                          : edge.connection.upstream_schema_id;
        copy_if_present(parent, address, child, edge.from_node_id, edge.from_pin_id,
                        upstream_schema, edge.from_type_id);
        bindings.push_back({edge.to_pin_id, edge.from_node_id, edge.from_pin_id, upstream_schema,
                            edge.from_type_id, edge.to_type_id});
    }
    child.set_data_input_bindings(node.node_id, std::move(bindings));
}

void merge_child_facts(RunContext& parent, RunContext& child) {
    for (auto diagnostic : child.diagnostic_sink().collect_all()) {
        if (diagnostic.run_id.empty()) diagnostic.run_id = parent.run_id();
        parent.diagnostic_sink().emit(std::move(diagnostic));
    }
    for (const auto& [node_id, attributes] : child.all_node_provenance_attributes()) {
        parent.merge_node_provenance_attributes(node_id, attributes);
    }
}

void propagate_child_control(RunContext& parent, const RunContext& child) {
    if (child.cancellation_token().is_cancelled()) {
        parent.request_cancel();
    } else if (child.pause_requested()) {
        parent.request_pause(child.pause_reason());
    }
}

Status activation_error(const compiler::PlanNode& node, std::string message) noexcept {
    return Status::Error(ErrorCode::kTaskFailed, std::move(message), "runtime.node_activation",
                         node.node_id, {}, {},
                         "Inspect the node diagnostic and retry from the last committed boundary.");
}

Status report_debug_boundary(const compiler::ExecutionPlan& plan, const compiler::PlanNode& node,
                             const ContextAddress& context, debug::DebugBoundaryKind kind,
                             RunContext& values, RunContext& run_context) {
    auto controller = run_context.debug_controller();
    if (!controller) return Status::Ok();
    auto captured = debug::capture_node_watches(node, kind, values, *controller);
    if (!captured.ok()) return captured;

    debug::DebugBoundary boundary;
    const auto language = run_context.node_provenance_attributes(node.node_id);
    const auto language_value = [&](std::string_view key) -> std::string {
        const auto found = language.find(std::string(key));
        return found == language.end() ? std::string{} : found->second;
    };
    boundary.kind = kind;
    boundary.asset_id = language_value("language.asset_id");
    if (boundary.asset_id.empty()) {
        boundary.asset_id =
            plan.language.root_asset_id.empty() ? plan.graph_id : plan.language.root_asset_id;
    }
    boundary.call_site_path = language_value("language.call_site_path");
    if (boundary.call_site_path.empty()) boundary.call_site_path = context.canonical();
    boundary.node_id = language_value("language.source_node_id");
    if (boundary.node_id.empty()) boundary.node_id = node.node_id;
    const auto status = controller->on_boundary(boundary);
    const auto debug_status = controller->status();

    trace::TraceEvent event;
    event.channel = trace::TraceChannel::kDebug;
    event.importance = trace::TraceImportance::kAuditCritical;
    event.name = "debug.hybrid_boundary";
    event.node_id = node.node_id;
    event.attributes.emplace("boundary", std::string(debug::to_string(kind)));
    event.attributes.emplace("context", context.canonical());
    event.attributes.emplace("breakpoint_id", debug_status.breakpoint_id);
    (void)run_context.record_trace_event(std::move(event));
    run_context.merge_node_provenance_attributes(
        node.node_id,
        {
            {"debug.session_id", debug_status.debug_session_id},
            {"debug.last_boundary", std::string(debug::to_string(kind))},
            {"debug.breakpoint_hits", std::to_string(debug_status.breakpoint_hit_count)},
        });
    return status;
}

}  // namespace

Status NodeActivationEngine::execute(const compiler::ExecutionPlan& plan,
                                     const compiler::PlanNode& node, RunContext& run_context,
                                     const ContextAddress& context,
                                     ActivationId activation_id) const noexcept {
    const bool language_call = node.language.kind == blueprint::LanguageNodeKind::kCall ||
                               node.language.kind == blueprint::LanguageNodeKind::kInterfaceCall;
    const NodeExecutor* executor = nullptr;
    if (language_call) {
        if (language_runtime_ == nullptr) {
            return activation_error(node, "Blueprint language runtime is not configured");
        }
    } else if (node_executors_ != nullptr) {
        executor = node_executors_->find_executor(node);
    }
    if (activation_id.empty()) {
        return activation_error(node, "Activation id must not be empty");
    }
    if (run_context.cancellation_token().is_cancelled()) {
        return Status::Error(ErrorCode::kCancelled, "Run was cancelled before node activation",
                             "runtime.node_activation", node.node_id, {}, {},
                             "Resume with a new run after resolving the cancellation reason.");
    }

    RunContext child(run_context.run_id(), run_context.workflow_name());
    child.inherit_inline_budget(run_context);
    child.set_external_control(run_context.shared_control());
    child.set_thread_pool(run_context.thread_pool());
    child.set_resource_manager(&run_context.resource_manager());
    child.set_cache_store(run_context.cache_store());
    child.set_trace_recorder(run_context.shared_trace_recorder());
    child.set_debug_controller(run_context.debug_controller());
    child.set_event_sink(
        [&run_context](const ExecutionEvent& event) { run_context.emit_event(event); });

    copy_activation_inputs(plan, node, run_context, context, child);
    auto materialized = materialize_plan_node_inputs(plan, node, child, adapter_executors_);
    if (!materialized.ok()) {
        merge_child_facts(run_context, child);
        return materialized;
    }
    for (const auto& input : node.inputs) {
        if (input.kind != blueprint::PinKind::kData ||
            !child.has_data(node.node_id, input.pin_id, input.schema_id, input.type_id)) {
            continue;
        }
        const auto bytes = child.get_data(node.node_id, input.pin_id, input.schema_id,
                                          input.type_id);
        child.set_node_provenance_attribute(
            node.node_id, "activation.input." + input.pin_id + ".digest",
            hashing::sha256(std::string_view(reinterpret_cast<const char*>(bytes.data()),
                                             bytes.size())));
    }
    std::optional<cache::CacheKey> cache_key;
    if (cache_eligible(node) && run_context.cache_store() != nullptr) {
        auto built = build_hybrid_cache_key(plan, node, child);
        if (built.ok()) {
            cache_key = std::move(built).value();
            run_context.set_cache_key(node.node_id, *cache_key);
        } else {
            emit_cache_warning(run_context, node, "OO-HYBRID-CACHE-KEY-001", built.status());
        }
    }
    auto before_debug = report_debug_boundary(
        plan, node, context, debug::DebugBoundaryKind::kBeforeNode, child, run_context);
    if (!before_debug.ok()) {
        merge_child_facts(run_context, child);
        return before_debug;
    }

    ActivationContext transaction(run_context, context, activation_id, node.node_id);
    try {
        if (cache_key.has_value() && run_context.cache_store() != nullptr) {
            auto cached = detail::read_runtime_cache(*run_context.cache_store(), *cache_key);
            if (cached.ok()) {
                const auto before_cache = child.checkpoint_node_data({node.node_id});
                auto restored = restore_hybrid_cache_entry(node, cached.value(), child);
                if (restored.ok())
                    restored = detail::validate_domain_node_values(node, child, true);
                if (restored.ok()) {
                    for (const auto& output : sorted_data_pins(node.outputs)) {
                        transaction.put_data(output.pin_id, output.schema_id, output.type_id,
                                             child.get_data(node.node_id, output.pin_id,
                                                            output.schema_id, output.type_id));
                    }
                    child.set_node_provenance_attribute(node.node_id, "runtime.cache.hit", "true");
                    child.set_node_provenance_attribute(node.node_id, "runtime.cache.key",
                                                        cache_key->to_string());
                    auto after_debug = report_debug_boundary(plan, node, context,
                                                             debug::DebugBoundaryKind::kAfterNode,
                                                             child, run_context);
                    if (!after_debug.ok()) {
                        transaction.rollback();
                        merge_child_facts(run_context, child);
                        return after_debug;
                    }
                    merge_child_facts(run_context, child);
                    auto committed = transaction.commit();
                    if (!committed.ok()) return committed;
                    run_context.mark_cached_node(node.node_id);
                    run_context.merge_node_provenance_attributes(
                        node.node_id,
                        {
                            {"activation.id", activation_id},
                            {"activation.context", transaction.address().canonical()},
                            {"activation.context_digest", transaction.address().digest()},
                        });
                    return Status::Ok();
                }
                const auto rollback_cache =
                    child.restore_node_checkpoint_data({node.node_id}, before_cache);
                if (!rollback_cache.ok()) return rollback_cache;
                emit_cache_warning(run_context, node, "OO-HYBRID-CACHE-RESTORE-001", restored);
            } else if (cached.status().code() != ErrorCode::kFileNotFound) {
                emit_cache_warning(run_context, node, "OO-HYBRID-CACHE-READ-001", cached.status());
            }
        }
        child.set_node_provenance_attribute(node.node_id, "runtime.cache.hit", "false");
        if (language_call) {
            std::map<std::string, RunContext::DataPayload> inputs;
            for (const auto& input : node.inputs) {
                if (input.kind != blueprint::PinKind::kData ||
                    !child.has_data(node.node_id, input.pin_id, input.schema_id, input.type_id)) {
                    continue;
                }
                inputs.emplace(input.pin_id, child.get_data(node.node_id, input.pin_id,
                                                            input.schema_id, input.type_id));
            }
            auto invoked = language_runtime_->invoke(
                node.language.target_asset_id,
                context_component_identity(
                    "call_site", {plan.language.root_asset_id, context.canonical(), node.node_id}),
                std::move(inputs), child);
            if (!invoked.ok()) {
                transaction.rollback();
                merge_child_facts(run_context, child);
                return invoked.status();
            }
            if (invoked.value().paused) {
                transaction.rollback();
                merge_child_facts(run_context, child);
                return Status::Error(
                    ErrorCode::kPaused,
                    "language activation yielded a continuation; resume through the owning "
                    "scheduler",
                    "runtime.activation", node.node_id, {}, "language.checkpoint",
                    "Use the hierarchical scheduler to preserve and resume this call frame.");
            }
            child.set_node_provenance_attribute(
                node.node_id, "language.completed_with_recovery",
                invoked.value().completed_with_recovery ? "true" : "false");
            const auto attributes = child.node_provenance_attributes(node.node_id);
            child.set_node_provenance_attribute(node.node_id,
                                                attributes.contains("language.frame_id")
                                                    ? "language.child_frame_id"
                                                    : "language.frame_id",
                                                invoked.value().frame_id);
            child.set_node_provenance_attribute(node.node_id, "language.state_digest",
                                                invoked.value().state_digest);
            for (const auto& output : node.outputs) {
                if (output.kind != blueprint::PinKind::kData) continue;
                const auto value = invoked.value().outputs.find(output.pin_id);
                if (value == invoked.value().outputs.end()) continue;
                child.put_data(node.node_id, output.pin_id, output.schema_id, output.type_id,
                               value->second);
            }
        } else {
            if (executor == nullptr) {
                transaction.rollback();
                return activation_error(node, "No executor is registered for manifest node '" +
                                                  node.manifest_node_id + "'");
            }
            (*executor)(node, child);
        }
        auto validated_outputs = detail::validate_domain_node_values(node, child, true);
        if (!validated_outputs.ok()) {
            transaction.rollback();
            merge_child_facts(run_context, child);
            return validated_outputs;
        }
        for (const auto& output : node.outputs) {
            if (output.kind != blueprint::PinKind::kData) continue;
            if (!child.has_data(node.node_id, output.pin_id, output.schema_id, output.type_id)) {
                continue;
            }
            transaction.put_data(
                output.pin_id, output.schema_id, output.type_id,
                child.get_data(node.node_id, output.pin_id, output.schema_id, output.type_id));
        }
        auto after_debug = report_debug_boundary(
            plan, node, context, debug::DebugBoundaryKind::kAfterNode, child, run_context);
        if (!after_debug.ok()) {
            transaction.rollback();
            merge_child_facts(run_context, child);
            return after_debug;
        }
        merge_child_facts(run_context, child);
        auto committed = transaction.commit();
        if (!committed.ok()) return committed;

        if (cache_key.has_value() && run_context.cache_store() != nullptr) {
            auto entry = build_hybrid_cache_entry(node, child);
            if (entry.ok()) {
                const auto stored = detail::write_runtime_cache(*run_context.cache_store(),
                                                                *cache_key, entry.value());
                if (!stored.ok()) {
                    emit_cache_warning(run_context, node, "OO-HYBRID-CACHE-WRITE-001", stored);
                }
            } else {
                emit_cache_warning(run_context, node, "OO-HYBRID-CACHE-PACK-001", entry.status());
            }
        }

        run_context.merge_node_provenance_attributes(
            node.node_id, {
                              {"activation.id", activation_id},
                              {"activation.context", transaction.address().canonical()},
                              {"activation.context_digest", transaction.address().digest()},
                          });
        propagate_child_control(run_context, child);
        return Status::Ok();
    } catch (const std::exception& error) {
        transaction.rollback();
        merge_child_facts(run_context, child);
        auto status = activation_error(node, "Node executor failed: " + std::string(error.what()));
        run_context.diagnostic_sink().emit(
            diagnostics::Diagnostic::from_status(status, run_context.run_id(), node.node_id));
        return status;
    } catch (...) {
        transaction.rollback();
        merge_child_facts(run_context, child);
        auto status = activation_error(node, "Node executor failed with an unknown exception");
        run_context.diagnostic_sink().emit(
            diagnostics::Diagnostic::from_status(status, run_context.run_id(), node.node_id));
        return status;
    }
}

Status NodeActivationEngine::materialize_inputs(const compiler::ExecutionPlan& plan,
                                                const compiler::PlanNode& node,
                                                RunContext& run_context,
                                                const ContextAddress& context,
                                                ActivationId activation_id) const noexcept {
    if (activation_id.empty()) {
        return activation_error(node, "Activation id must not be empty");
    }

    RunContext child(run_context.run_id(), run_context.workflow_name());
    child.inherit_inline_budget(run_context);
    child.set_external_control(run_context.shared_control());
    child.set_thread_pool(run_context.thread_pool());
    child.set_resource_manager(&run_context.resource_manager());
    child.set_cache_store(run_context.cache_store());
    child.set_trace_recorder(run_context.shared_trace_recorder());
    child.set_debug_controller(run_context.debug_controller());
    child.set_event_sink(
        [&run_context](const ExecutionEvent& event) { run_context.emit_event(event); });

    copy_activation_inputs(plan, node, run_context, context, child);
    auto materialized = materialize_plan_node_inputs(plan, node, child, adapter_executors_);
    if (!materialized.ok()) {
        merge_child_facts(run_context, child);
        return materialized;
    }

    ActivationContext transaction(run_context, context, std::move(activation_id), node.node_id);
    for (const auto& input : node.inputs) {
        if (input.kind != blueprint::PinKind::kData ||
            !child.has_data(node.node_id, input.pin_id, input.schema_id, input.type_id)) {
            continue;
        }
        transaction.put_data(
            input.pin_id, input.schema_id, input.type_id,
            child.get_data(node.node_id, input.pin_id, input.schema_id, input.type_id));
    }
    merge_child_facts(run_context, child);
    return transaction.commit();
}

}  // namespace openocean::runtime
