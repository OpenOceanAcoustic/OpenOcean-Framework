#include "openocean/simulation/runtime.hpp"

#include <algorithm>
#include <map>
#include <memory>
#include <unordered_map>
#include <unordered_set>

#include "openocean/cache/cache_store.hpp"
#include "openocean/cache/fingerprint.hpp"
#include "openocean/debug/watch_capture.hpp"
#include "openocean/hashing/hash_builder.hpp"
#include "openocean/identity/execution_identity.hpp"
#include "openocean/io/json.hpp"
#include "openocean/provenance/provenance_writer.hpp"
#include "openocean/provenance/run_snapshot.hpp"
#include "openocean/runtime/blueprint_language_runtime.hpp"
#include "openocean/runtime/hybrid_token_executor.hpp"
#include "openocean/runtime/run_context.hpp"
#include "openocean/versioning/version_lock.hpp"

namespace openocean::simulation {
namespace {

std::string payload_digest(const runtime::RunContext::DataPayload& payload) {
    hashing::HashBuilder builder;
    builder.update(payload.data(), payload.size());
    return builder.finalize().to_hex();
}

const compiler::PlanNode* find_node(const compiler::ExecutionPlan& plan, std::string_view id) {
    const auto it = std::find_if(plan.nodes.begin(), plan.nodes.end(),
                                 [&](const auto& node) { return node.node_id == id; });
    return it == plan.nodes.end() ? nullptr : &*it;
}

const compiler::PlanPinContract* find_pin(const std::vector<compiler::PlanPinContract>& pins,
                                          std::string_view id) {
    const auto it =
        std::find_if(pins.begin(), pins.end(), [&](const auto& pin) { return pin.pin_id == id; });
    return it == pins.end() ? nullptr : &*it;
}

runtime::ExecutionEvent event_fact(runtime::ExecutionEvent::Type type,
                                   const compiler::ExecutionPlan& plan,
                                   const compiler::PlanNode& node, const SimulationEvent& event,
                                   std::string message = {}) {
    runtime::ExecutionEvent fact;
    fact.type = type;
    const auto node_index = static_cast<std::size_t>(&node - plan.nodes.data());
    fact.task_id = static_cast<runtime::TaskId>(node_index + 1U);
    fact.run_id = {};
    fact.graph_id = plan.graph_id;
    fact.plan_id = plan.id;
    fact.node_id = node.node_id;
    fact.manifest_node_id = node.manifest_node_id;
    fact.plugin_id = node.plugin_id;
    fact.node_name = node.manifest_node_id;
    fact.message = "event=" + event.event_id +
                   ";time_ns=" + std::to_string(event.time.nanoseconds()) +
                   ";priority=" + std::to_string(event.priority) +
                   ";sequence=" + std::to_string(event.sequence) +
                   (message.empty() ? std::string{} : ";" + std::move(message));
    return fact;
}

Status simulation_error(std::string message) {
    return Status::Error(ErrorCode::kRuntimeError, std::move(message), "simulation_runtime");
}

Result<cache::CacheKey> activation_cache_key(const compiler::ExecutionPlan& plan,
                                             const compiler::PlanNode& node,
                                             const SimulationEvent& event,
                                             const runtime::RunContext& context) {
    cache::FingerprintBuilder builder;
    builder.feed_param("plan.blueprint_digest", plan.blueprint_digest);
    builder.feed_param("node.configuration_digest", node.configuration_digest);
    builder.feed_param("simulation.time_ns", event.time.nanoseconds());
    builder.feed_param("simulation.priority", static_cast<std::int64_t>(event.priority));
    builder.feed_param("simulation.event_payload_digest",
                       event.payload_digest.empty() ? payload_digest(event.payload)
                                                    : event.payload_digest);
    for (const auto& input : node.inputs) {
        if (input.schema_id.empty() || input.type_id.empty()) continue;
        const bool present =
            context.has_data(node.node_id, input.pin_id, input.schema_id, input.type_id);
        builder.feed_param("input." + input.pin_id + ".present",
                           static_cast<std::int64_t>(present ? 1 : 0));
        if (present) {
            const auto bytes =
                context.get_data(node.node_id, input.pin_id, input.schema_id, input.type_id);
            builder.feed_param("input." + input.pin_id + ".digest", payload_digest(bytes));
        }
    }
    builder.feed_plugin_version(node.plugin_id, node.plugin_version);
    auto fingerprint = builder.finalize_checked();
    if (!fingerprint.ok()) return Result<cache::CacheKey>::Error(fingerprint.status());
    cache::CacheKey key;
    key.fingerprint = fingerprint.value().digest;
    key.node_name = node.node_id + ".simulation_activation";
    key.plugin_version = node.plugin_version;
    return Result<cache::CacheKey>::Ok(std::move(key));
}

cache::CacheEntry activation_cache_entry(const compiler::PlanNode& node,
                                         runtime::RunContext& context) {
    nlohmann::json outputs = nlohmann::json::array();
    for (const auto& pin : node.outputs) {
        if (pin.schema_id.empty() || pin.type_id.empty()) continue;
        if (!context.has_data(node.node_id, pin.pin_id, pin.schema_id, pin.type_id)) continue;
        outputs.push_back(
            {{"pin_id", pin.pin_id},
             {"schema_id", pin.schema_id},
             {"type_id", pin.type_id},
             {"payload", context.get_data(node.node_id, pin.pin_id, pin.schema_id, pin.type_id)}});
    }
    const auto text = outputs.dump();
    cache::CacheEntry entry;
    entry.data.assign(text.begin(), text.end());
    entry.content_type = "application/vnd.openocean.simulation-activation+json";
    entry.producer = node.manifest_node_id;
    return entry;
}

Status restore_activation_cache(const compiler::PlanNode& node, const cache::CacheEntry& entry,
                                runtime::RunContext& context) {
    try {
        const std::string text(entry.data.begin(), entry.data.end());
        const auto outputs = io::parse_json_or_throw(text);
        if (!outputs.is_array()) throw std::runtime_error("outputs");
        for (const auto& item : outputs) {
            const auto pin_id = item.at("pin_id").get<std::string>();
            const auto* pin = find_pin(node.outputs, pin_id);
            if (pin == nullptr || pin->schema_id.empty() || pin->type_id.empty() ||
                item.at("schema_id").get<std::string>() != pin->schema_id ||
                item.at("type_id").get<std::string>() != pin->type_id) {
                throw std::runtime_error("contract");
            }
            context.put_data(node.node_id, pin->pin_id, pin->schema_id, pin->type_id,
                             item.at("payload").get<runtime::RunContext::DataPayload>());
        }
        return Status::Ok();
    } catch (const std::exception&) {
        return Status::Error(ErrorCode::kCacheCorrupt,
                             "simulation activation cache entry is malformed");
    }
}

class SimulationSnapshotSession {
public:
    SimulationSnapshotSession(runtime::RunContext& context, const compiler::ExecutionPlan& plan)
        : context_(context), plan_(plan), enabled_(context.run_snapshot_enabled()) {
        if (!enabled_) return;
        original_sink_ = context_.event_sink();
        builder_ = std::make_unique<provenance::RunSnapshotBuilder>(context_.run_id(),
                                                                    plan_.graph_id, plan_.id);
        builder_->set_workflow_name(context_.workflow_name());
        context_.set_event_sink([this](const runtime::ExecutionEvent& event) {
            builder_->record_event(event);
            if (original_sink_) original_sink_(event);
        });
    }

    ~SimulationSnapshotSession() {
        if (enabled_) context_.set_event_sink(std::move(original_sink_));
    }

    void write(const SimulationExecutionResult& result) {
        if (!enabled_ || !builder_) return;
        builder_->record_diagnostics(context_.diagnostic_sink());
        const auto outcome = result.simulation.state == SimulationRunState::kPaused
                                 ? provenance::RunOutcome::kPaused
                                 : (result.simulation.state == SimulationRunState::kCancelled
                                        ? provenance::RunOutcome::kCancelled
                                        : (result.status.ok() ? provenance::RunOutcome::kSucceeded
                                                              : provenance::RunOutcome::kFailed));
        auto snapshot = builder_->finish(outcome);
        for (const auto& node : plan_.nodes) {
            const auto found =
                std::find_if(snapshot.nodes.begin(), snapshot.nodes.end(),
                             [&](const auto& record) { return record.node_id == node.node_id; });
            if (found != snapshot.nodes.end()) continue;
            provenance::NodeExecutionRecord record;
            record.node_id = node.node_id;
            record.manifest_node_id = node.manifest_node_id;
            record.plugin_id = node.plugin_id;
            record.node_name = node.manifest_node_id;
            record.attributes["lifecycle.state"] = "not_activated";
            snapshot.nodes.push_back(std::move(record));
        }
        for (auto& record : snapshot.nodes) {
            const auto attributes = context_.node_provenance_attributes(record.node_id);
            record.attributes.insert(attributes.begin(), attributes.end());
        }
        snapshot.attributes["plan_version"] = std::to_string(plan_.version);
        if (!plan_.language.empty()) {
            snapshot.attributes["language.root_asset_id"] = plan_.language.root_asset_id;
            snapshot.attributes["language.program_digest"] = plan_.language.digest;
            snapshot.attributes["language.callable_count"] =
                std::to_string(plan_.language.callables.size());
        }
        snapshot.attributes["blueprint.format_version"] = "2";
        snapshot.attributes["blueprint.revision"] = std::to_string(plan_.blueprint_revision);
        snapshot.attributes["blueprint.content_digest"] = plan_.blueprint_digest;
        const auto fingerprint = cache::fingerprint_execution_plan(plan_);
        if (fingerprint.ok()) snapshot.attributes["plan_digest"] = fingerprint.value().to_hex();
        snapshot.attributes["simulation.enabled"] = "true";
        snapshot.attributes["simulation.state"] =
            result.simulation.state == SimulationRunState::kFailed || !result.status.ok()
                ? "failed"
                : (result.simulation.state == SimulationRunState::kPaused
                       ? "paused"
                       : (result.simulation.state == SimulationRunState::kCancelled ? "cancelled"
                                                                                    : "completed"));
        snapshot.attributes["simulation.processed_events"] =
            std::to_string(result.simulation.processed_events);
        snapshot.attributes["simulation.emitted_events"] =
            std::to_string(result.simulation.emitted_events);
        snapshot.attributes["simulation.pending_events"] =
            std::to_string(result.simulation.pending_events);
        if (result.simulation.current_time_ns.has_value()) {
            snapshot.attributes["simulation.current_time_ns"] =
                std::to_string(*result.simulation.current_time_ns);
        }
        if (!result.simulation.checkpoint_path.empty()) {
            snapshot.attributes["simulation.checkpoint_path"] =
                result.simulation.checkpoint_path.string();
            snapshot.attributes["checkpoint.resumable"] = "true";
        }
        if (!result.simulation.external_event_log_path.empty()) {
            snapshot.attributes["simulation.external_event_log_path"] =
                result.simulation.external_event_log_path.string();
            snapshot.attributes["simulation.external_event_log_digest"] =
                result.simulation.external_event_log_digest;
        }
        provenance::SimulationSnapshotSummary simulation_summary;
        simulation_summary.state = snapshot.attributes["simulation.state"];
        simulation_summary.processed_events = result.simulation.processed_events;
        simulation_summary.emitted_events = result.simulation.emitted_events;
        simulation_summary.pending_events = result.simulation.pending_events;
        simulation_summary.current_time_ns = result.simulation.current_time_ns;
        simulation_summary.checkpoint_path = result.simulation.checkpoint_path.string();
        simulation_summary.external_event_log_path =
            result.simulation.external_event_log_path.string();
        simulation_summary.external_event_log_digest = result.simulation.external_event_log_digest;
        snapshot.simulation = std::move(simulation_summary);
        provenance::ProvenanceWriter writer;
        context_.set_last_run_snapshot_status(
            writer.write_json(snapshot, context_.run_snapshot_path()));
    }

private:
    runtime::RunContext& context_;
    const compiler::ExecutionPlan& plan_;
    bool enabled_ = false;
    runtime::RunContext::EventSink original_sink_;
    std::unique_ptr<provenance::RunSnapshotBuilder> builder_;
};

}  // namespace

SimulationEventControl::SimulationEventControl(std::size_t capacity)
    : capacity_(capacity == 0 ? 1 : capacity) {}

Status SimulationEventControl::submit(SimulationEvent event) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (closed_) return Status::Error(ErrorCode::kCancelled, "external simulation input is closed");
    if (events_.size() >= capacity_) {
        return Status::Error(ErrorCode::kResourceExhausted,
                             "external simulation event queue is full");
    }
    if (event.event_id.empty() || event.target_node_id.empty() || event.target_pin_id.empty() ||
        event.time.nanoseconds() < 0) {
        return Status::Error(ErrorCode::kInvalidArgument,
                             "external simulation event identity is invalid");
    }
    event.external = true;
    event.sequence = next_external_sequence_++;
    event.payload_digest = payload_digest(event.payload);
    events_.push_back(std::move(event));
    cv_.notify_one();
    return Status::Ok();
}

void SimulationEventControl::close() noexcept {
    std::lock_guard<std::mutex> lock(mutex_);
    closed_ = true;
    cv_.notify_all();
}

std::vector<SimulationEvent> SimulationEventControl::wait_and_drain(
    std::chrono::milliseconds timeout) {
    std::unique_lock<std::mutex> lock(mutex_);
    cv_.wait_for(lock, timeout, [&] { return closed_ || !events_.empty(); });
    std::vector<SimulationEvent> result;
    result.reserve(events_.size());
    while (!events_.empty()) {
        result.push_back(std::move(events_.front()));
        events_.pop_front();
    }
    return result;
}

bool SimulationEventControl::closed_and_empty() const noexcept {
    std::lock_guard<std::mutex> lock(mutex_);
    return closed_ && events_.empty();
}

SimulationExecutionResult SimulationRuntime::execute(const compiler::ExecutionPlan& plan,
                                                     runtime::RunContext& context,
                                                     const SimulationRunOptions& options) {
    SimulationExecutionResult result;
    SimulationSnapshotSession snapshot_session(context, plan);
    if (!plan.simulation.enabled) {
        result.status = Status::Error(ErrorCode::kInvalidArgument,
                                      "simulation runtime requires an enabled SimulationSpec");
        return result;
    }
    if (node_executors_ == nullptr) {
        result.status = Status::Error(ErrorCode::kInvalidArgument,
                                      "simulation runtime requires node executors");
        return result;
    }

    compiler::ExecutionPlan batch_plan = plan;
    batch_plan.nodes.erase(
        std::remove_if(
            batch_plan.nodes.begin(), batch_plan.nodes.end(),
            [](const auto& node) { return node.execution.mode != NodeExecutionMode::kBatch; }),
        batch_plan.nodes.end());
    batch_plan.edges.erase(
        std::remove_if(
            batch_plan.edges.begin(), batch_plan.edges.end(),
            [&](const auto& edge) {
                const bool supported_edge =
                    edge.kind == blueprint::EdgeKind::kData ||
                    (plan.execution_model == blueprint::GraphExecutionModel::kHybridToken &&
                     edge.kind == blueprint::EdgeKind::kExec);
                return !supported_edge || find_node(batch_plan, edge.from_node_id) == nullptr ||
                       find_node(batch_plan, edge.to_node_id) == nullptr;
            }),
        batch_plan.edges.end());
    batch_plan.topological_order.erase(
        std::remove_if(batch_plan.topological_order.begin(), batch_plan.topological_order.end(),
                       [&](const auto& id) { return find_node(batch_plan, id) == nullptr; }),
        batch_plan.topological_order.end());
    batch_plan.simulation.enabled = false;

    if (!batch_plan.nodes.empty()) {
        runtime::ExecutionResult batch;
        if (batch_plan.execution_model == blueprint::GraphExecutionModel::kHybridToken) {
            runtime::HybridTokenExecutor hybrid(node_executors_, adapter_executors_,
                                                blueprint_language_runtime_);
            batch = hybrid.execute(batch_plan, context);
        } else {
            runtime::DAGExecutor dag;
            dag.set_node_executor_registry(node_executors_);
            dag.set_contract_adapter_executor_registry(adapter_executors_);
            dag.set_blueprint_language_runtime(blueprint_language_runtime_);
            batch = dag.execute(batch_plan, context);
        }
        result.execution = batch;
        if (!batch.all_succeeded) {
            result.status = simulation_error("batch initialization failed before simulation");
            return result;
        }
    }

    DeterministicScheduler scheduler(plan.simulation.limits);
    ExternalEventLogWriter event_writer(options.external_event_log_path);
    std::optional<SimulationCheckpoint> restored_checkpoint;
    if (!options.resume_checkpoint_path.empty()) {
        auto checkpoint = read_simulation_checkpoint(options.resume_checkpoint_path);
        if (!checkpoint.ok()) {
            result.status = checkpoint.status();
            return result;
        }
        const auto& value = checkpoint.value();
        if (value.graph_id != plan.graph_id || value.plan_id != plan.id ||
            value.blueprint_digest != plan.blueprint_digest ||
            (!options.version_lock_digest.empty() &&
             value.version_lock_digest != options.version_lock_digest)) {
            result.status = simulation_error("simulation checkpoint identity mismatch");
            return result;
        }
        result.status =
            scheduler.restore(value.pending_events, value.next_sequence, value.current_time_ns);
        if (!result.status.ok()) return result;
        restored_checkpoint = value;
        if (!value.language_states.empty()) {
            if (language_state_store_ == nullptr) {
                result.status = simulation_error(
                    "checkpoint contains Blueprint language state but no state store is installed");
                return result;
            }
            std::map<runtime::StateAddress, runtime::RunContext::DataPayload> values;
            for (const auto& state : value.language_states) {
                auto address = state.address;
                if (address.run_id.value() != value.run_id) {
                    result.status =
                        simulation_error("checkpoint language state belongs to a different run");
                    return result;
                }
                address.run_id = contracts::RunId(context.run_id());
                values.emplace(std::move(address), state.inline_bytes);
            }
            result.status = language_state_store_->restore(std::move(values));
            if (!result.status.ok()) return result;
        }
    } else {
        for (auto event : options.initial_events) {
            if (options.external_event_mode == ExternalEventMode::kRecord && event.external) {
                const auto persisted = event_writer.append(event);
                if (!persisted.ok()) {
                    result.status = persisted;
                    return result;
                }
            }
            const auto status = scheduler.enqueue(event);
            if (!status.ok()) {
                result.status = status;
                return result;
            }
        }
        if (options.external_event_mode == ExternalEventMode::kReplay) {
            auto log = read_external_event_log(options.external_event_log_path);
            if (!log.ok()) {
                result.status = log.status();
                return result;
            }
            for (const auto& record : log.value().records) {
                auto event = record.event;
                const auto status = scheduler.enqueue(event);
                if (!status.ok()) {
                    result.status = status;
                    return result;
                }
            }
            result.simulation.external_event_log_digest = log.value().content_digest;
        }
        for (const auto& domain : plan.simulation.time_domains) {
            if (domain.mode != TimeDomainMode::kFixedStep) continue;
            auto ticks = schedule_clock_domain(domain, plan.simulation.limits);
            if (!ticks.ok()) {
                result.status = ticks.status();
                return result;
            }
            for (const auto& node : plan.nodes) {
                if (node.execution.mode != NodeExecutionMode::kFixedStep ||
                    node.execution.time_domain_id != domain.id)
                    continue;
                for (auto tick : ticks.value()) {
                    tick.target_node_id = node.node_id;
                    tick.target_pin_id = "clock";
                    const auto status = scheduler.enqueue(tick);
                    if (!status.ok()) {
                        result.status = status;
                        return result;
                    }
                }
            }
        }
    }

    std::unordered_map<std::string, std::unique_ptr<StatefulExecutor>> stateful;
    if (restored_checkpoint.has_value()) {
        if (!restored_checkpoint->node_states.empty() && stateful_executors_ == nullptr) {
            result.status = simulation_error(
                "checkpoint contains state but no StatefulExecutor registry is installed");
            return result;
        }
        for (const auto& state : restored_checkpoint->node_states) {
            const auto* node = find_node(plan, state.node_id);
            if (node == nullptr || !node->execution.stateful ||
                !state.artifact_descriptor_json.empty()) {
                result.status = simulation_error(
                    "checkpoint state does not match a restorable inline stateful node");
                return result;
            }
            auto created = stateful_executors_->create(runtime::node_executor_key(*node));
            if (!created.ok()) {
                result.status = created.status();
                return result;
            }
            StateCheckpointPayload payload;
            payload.schema_id = state.schema_id;
            payload.schema_version = state.schema_version;
            payload.bytes = state.inline_bytes;
            try {
                payload.digest = hashing::Digest::from_hex(state.digest);
            } catch (const std::exception&) {
                result.status = simulation_error("checkpoint state digest is malformed");
                return result;
            }
            const auto restored = created.value()->restore(payload);
            if (!restored.ok()) {
                result.status = restored;
                return result;
            }
            stateful.emplace(state.node_id, std::move(created.value()));
        }
    }
    std::unordered_set<std::string> activated_nodes;
    std::unordered_set<std::string> completed_nodes;
    auto handler = [&](const SimulationEvent& event) -> Result<std::vector<SimulationEvent>> {
        const auto* node = find_node(plan, event.target_node_id);
        if (node == nullptr || node->execution.mode == NodeExecutionMode::kBatch) {
            return Result<std::vector<SimulationEvent>>::Error(
                ErrorCode::kInvalidArgument, "event targets an unknown or batch-only node");
        }
        if (auto controller = context.debug_controller()) {
            const auto captured =
                debug::capture_event_watches(node->language.interface_asset_id,
                                             node->language.method_id, event.payload, *controller);
            if (!captured.ok()) {
                return Result<std::vector<SimulationEvent>>::Error(captured);
            }
            debug::DebugBoundary boundary;
            boundary.kind = debug::DebugBoundaryKind::kBeforeEvent;
            boundary.asset_id = plan.language.root_asset_id;
            boundary.node_id = node->node_id;
            boundary.interface_asset_id = node->language.interface_asset_id;
            boundary.method_id = node->language.method_id;
            const auto status = controller->on_boundary(boundary);
            if (!status.ok()) return Result<std::vector<SimulationEvent>>::Error(status);
        }
        activated_nodes.insert(node->node_id);
        trace::TraceEvent dequeued;
        dequeued.channel = trace::TraceChannel::kScheduler;
        dequeued.importance = trace::TraceImportance::kAuditCritical;
        dequeued.name = "simulation.event.dequeued";
        dequeued.node_id = node->node_id;
        dequeued.attributes.emplace("event_id", event.event_id);
        dequeued.attributes.emplace("time_ns", std::to_string(event.time.nanoseconds()));
        dequeued.attributes.emplace("priority", std::to_string(event.priority));
        dequeued.attributes.emplace("sequence", std::to_string(event.sequence));
        (void)context.record_trace_event(std::move(dequeued));
        auto started = event_fact(runtime::ExecutionEvent::Type::kTaskStarted, plan, *node, event);
        started.run_id = context.run_id();
        context.emit_event(started);
        auto fail_activation = [&](Status status) -> Result<std::vector<SimulationEvent>> {
            auto failed = event_fact(runtime::ExecutionEvent::Type::kTaskFailed, plan, *node, event,
                                     status.message());
            failed.run_id = context.run_id();
            context.emit_event(failed);
            completed_nodes.erase(node->node_id);
            return Result<std::vector<SimulationEvent>>::Error(std::move(status));
        };

        std::vector<SimulationEvent> emitted;
        try {
            const auto* input = find_pin(node->inputs, event.target_pin_id);
            if (input != nullptr && !input->schema_id.empty() && !input->type_id.empty() &&
                !event.payload.empty()) {
                context.put_data(node->node_id, input->pin_id, input->schema_id, input->type_id,
                                 event.payload);
            }
            const auto materialized =
                runtime::materialize_plan_node_inputs(plan, *node, context, adapter_executors_);
            if (!materialized.ok()) return fail_activation(materialized);
            if (node->execution.stateful) {
                auto& executor = stateful[node->node_id];
                if (!executor) {
                    if (stateful_executors_ == nullptr) {
                        return fail_activation(
                            Status::Error(ErrorCode::kCapabilityMissing,
                                          "stateful node has no StatefulExecutor registry"));
                    }
                    auto created = stateful_executors_->create(runtime::node_executor_key(*node));
                    if (!created.ok()) return fail_activation(created.status());
                    executor = std::move(created.value());
                }
                auto activation = executor->activate(event, context);
                if (!activation.ok()) return fail_activation(activation.status());
                emitted = std::move(activation.value().emitted_events);
                context.set_node_provenance_attribute(node->node_id, "simulation.state_digest",
                                                      activation.value().state_digest.to_hex());
            } else {
                bool cache_hit = false;
                std::optional<cache::CacheKey> key;
                if (node->execution.cache_policy == StateCachePolicy::kStateless &&
                    context.cache_store() != nullptr) {
                    auto built = activation_cache_key(plan, *node, event, context);
                    if (built.ok()) {
                        key = built.value();
                        auto cached = context.cache_store()->get(*key);
                        if (cached.ok() &&
                            restore_activation_cache(*node, cached.value(), context).ok()) {
                            cache_hit = true;
                            context.set_node_provenance_attribute(node->node_id, "simulation.cache",
                                                                  "hit");
                            context.set_node_provenance_attribute(
                                node->node_id, "simulation.cache_key", key->to_string());
                        }
                    }
                }
                if (!cache_hit) {
                    const bool language_call =
                        node->language.kind == blueprint::LanguageNodeKind::kCall ||
                        node->language.kind == blueprint::LanguageNodeKind::kInterfaceCall;
                    if (language_call) {
                        if (blueprint_language_runtime_ == nullptr) {
                            return fail_activation(Status::Error(
                                ErrorCode::kCapabilityMissing,
                                "event language node has no Blueprint language runtime"));
                        }
                        std::map<std::string, runtime::RunContext::DataPayload> inputs;
                        for (const auto& pin : node->inputs) {
                            if (pin.schema_id.empty() || pin.type_id.empty()) continue;
                            if (context.has_data(node->node_id, pin.pin_id, pin.schema_id,
                                                 pin.type_id)) {
                                inputs[pin.pin_id] = context.get_data(node->node_id, pin.pin_id,
                                                                      pin.schema_id, pin.type_id);
                            }
                        }
                        auto invoked = blueprint_language_runtime_->invoke(
                            node->language.target_asset_id,
                            plan.language.root_asset_id + "/" + node->node_id, std::move(inputs),
                            context);
                        if (!invoked.ok()) return fail_activation(invoked.status());
                        for (const auto& pin : node->outputs) {
                            if (pin.schema_id.empty() || pin.type_id.empty()) continue;
                            const auto value = invoked.value().outputs.find(pin.pin_id);
                            if (value != invoked.value().outputs.end()) {
                                context.put_data(node->node_id, pin.pin_id, pin.schema_id,
                                                 pin.type_id, value->second);
                            }
                        }
                    } else {
                        const auto* executor =
                            node_executors_->find_executor(node->manifest_node_id);
                        if (executor == nullptr) {
                            return fail_activation(
                                Status::Error(ErrorCode::kCapabilityMissing,
                                              "event node executor is not registered"));
                        }
                        (*executor)(*node, context);
                    }
                    if (key.has_value() && context.cache_store() != nullptr) {
                        const auto stored = context.cache_store()->put(
                            *key, activation_cache_entry(*node, context));
                        context.set_node_provenance_attribute(
                            node->node_id, "simulation.cache",
                            stored.ok() ? "miss_stored" : "miss_store_failed");
                        context.set_node_provenance_attribute(node->node_id, "simulation.cache_key",
                                                              key->to_string());
                    }
                }
                for (const auto& edge : plan.edges) {
                    if (edge.kind != blueprint::EdgeKind::kEvent ||
                        edge.from_node_id != node->node_id)
                        continue;
                    const auto* output = find_pin(node->outputs, edge.from_pin_id);
                    runtime::RunContext::DataPayload payload = event.payload;
                    if (output != nullptr && !output->schema_id.empty() &&
                        !output->type_id.empty() &&
                        context.has_data(node->node_id, output->pin_id, output->schema_id,
                                         output->type_id)) {
                        payload = context.get_data(node->node_id, output->pin_id, output->schema_id,
                                                   output->type_id);
                    }
                    emitted.push_back(SimulationEvent{
                        .event_id = event.event_id + "." + edge.edge_id,
                        .target_node_id = edge.to_node_id,
                        .target_pin_id = edge.to_pin_id,
                        .time = event.time,
                        .priority = find_node(plan, edge.to_node_id)->execution.priority,
                        .sequence = 0,
                        .payload = payload,
                        .payload_digest = payload.empty() ? std::string{} : payload_digest(payload),
                        .external = false});
                }
            }
        } catch (const std::exception& exception) {
            return fail_activation(Status::Error(ErrorCode::kTaskFailed, exception.what()));
        } catch (...) {
            return fail_activation(Status::Error(ErrorCode::kTaskFailed, "event activation threw"));
        }
        auto completed =
            event_fact(runtime::ExecutionEvent::Type::kTaskCompleted, plan, *node, event);
        completed.run_id = context.run_id();
        context.emit_event(completed);
        if (auto controller = context.debug_controller()) {
            debug::DebugBoundary boundary;
            boundary.kind = debug::DebugBoundaryKind::kAfterEvent;
            boundary.asset_id = plan.language.root_asset_id;
            boundary.node_id = node->node_id;
            boundary.interface_asset_id = node->language.interface_asset_id;
            boundary.method_id = node->language.method_id;
            const auto status = controller->on_boundary(boundary);
            if (!status.ok()) return Result<std::vector<SimulationEvent>>::Error(status);
        }
        completed_nodes.insert(node->node_id);
        if (!emitted.empty()) {
            trace::TraceEvent queued;
            queued.channel = trace::TraceChannel::kScheduler;
            queued.importance = trace::TraceImportance::kAuditCritical;
            queued.name = "simulation.events.emitted";
            queued.node_id = node->node_id;
            queued.attributes.emplace("count", std::to_string(emitted.size()));
            (void)context.record_trace_event(std::move(queued));
        }
        return Result<std::vector<SimulationEvent>>::Ok(std::move(emitted));
    };

    SimulationRunSummary aggregate;
    while (true) {
        if (context.cancellation_token().is_cancelled()) {
            aggregate.state = SimulationRunState::kCancelled;
            aggregate.pending_events = scheduler.pending_events();
            break;
        }
        if (context.pause_requested()) {
            aggregate.state = SimulationRunState::kPaused;
            aggregate.pending_events = scheduler.pending_events();
            break;
        }
        if (options.external_event_mode == ExternalEventMode::kLiveRecord &&
            options.external_event_control) {
            for (auto event : options.external_event_control->wait_and_drain(
                     scheduler.pending_events() == 0 ? std::chrono::milliseconds{100}
                                                     : std::chrono::milliseconds{0})) {
                const auto persisted = event_writer.append(event);
                if (!persisted.ok()) {
                    result.status = persisted;
                    result.simulation.state = SimulationRunState::kFailed;
                    snapshot_session.write(result);
                    return result;
                }
                const auto admitted = scheduler.enqueue(event);
                if (!admitted.ok()) {
                    result.status = admitted;
                    result.simulation.state = SimulationRunState::kFailed;
                    snapshot_session.write(result);
                    return result;
                }
            }
        }
        auto summary = scheduler.run(
            handler, [&] { return context.pause_requested(); },
            [&] { return context.cancellation_token().is_cancelled(); });
        if (!summary.ok()) {
            result.status = summary.status();
            result.simulation.state = SimulationRunState::kFailed;
            result.execution.total_tasks += activated_nodes.size();
            result.execution.failed += activated_nodes.empty() ? 0U : 1U;
            result.execution.succeeded += completed_nodes.size();
            snapshot_session.write(result);
            return result;
        }
        aggregate.state = summary.value().state;
        aggregate.processed_events += summary.value().processed_events;
        aggregate.emitted_events += summary.value().emitted_events;
        aggregate.pending_events = summary.value().pending_events;
        if (summary.value().final_time_ns.has_value()) {
            aggregate.final_time_ns = summary.value().final_time_ns;
        }
        result.simulation.state = aggregate.state;
        result.simulation.processed_events = aggregate.processed_events;
        result.simulation.emitted_events = aggregate.emitted_events;
        result.simulation.pending_events = aggregate.pending_events;
        result.simulation.current_time_ns = aggregate.final_time_ns;
        if (options.status_sink) options.status_sink(result.simulation);
        if (aggregate.state != SimulationRunState::kCompleted ||
            options.external_event_mode != ExternalEventMode::kLiveRecord ||
            !options.external_event_control || options.external_event_control->closed_and_empty())
            break;
    }
    result.simulation.state = aggregate.state;
    result.simulation.processed_events = aggregate.processed_events;
    result.simulation.emitted_events = aggregate.emitted_events;
    result.simulation.pending_events = aggregate.pending_events;
    result.simulation.current_time_ns = aggregate.final_time_ns;
    result.simulation.external_event_log_path = options.external_event_log_path;
    if (options.external_event_mode == ExternalEventMode::kRecord) {
        result.simulation.external_event_log_digest = event_writer.log().content_digest;
    }

    if (aggregate.state == SimulationRunState::kPaused && !options.checkpoint_path.empty()) {
        SimulationCheckpoint checkpoint;
        checkpoint.run_id = context.run_id();
        checkpoint.graph_id = plan.graph_id;
        checkpoint.plan_id = plan.id;
        checkpoint.blueprint_digest = plan.blueprint_digest;
        if (!options.version_lock_digest.empty()) {
            checkpoint.version_lock_digest = options.version_lock_digest;
        } else {
            const auto fingerprint = cache::fingerprint_execution_plan(plan);
            checkpoint.version_lock_digest =
                fingerprint.ok() ? fingerprint.value().to_hex() : std::string("unavailable");
        }
        checkpoint.current_time_ns = scheduler.current_time_ns().value_or(0);
        checkpoint.next_sequence = scheduler.next_sequence();
        checkpoint.processed_events = aggregate.processed_events;
        checkpoint.pending_events = scheduler.snapshot_pending_events();
        if (!result.simulation.external_event_log_digest.empty()) {
            checkpoint.external_event_log_path = options.external_event_log_path.string();
            checkpoint.external_event_log_digest = result.simulation.external_event_log_digest;
        }
        for (const auto& [node_id, executor] : stateful) {
            auto state = executor->checkpoint();
            if (!state.ok()) {
                result.status = state.status();
                result.simulation.state = SimulationRunState::kFailed;
                snapshot_session.write(result);
                return result;
            }
            checkpoint.node_states.push_back(
                NodeStateRecord{.node_id = node_id,
                                .schema_id = state.value().schema_id,
                                .schema_version = state.value().schema_version,
                                .digest = state.value().digest.to_hex(),
                                .inline_bytes = state.value().bytes,
                                .artifact_descriptor_json = {}});
        }
        if (language_state_store_ != nullptr) {
            for (const auto& [address, bytes] : language_state_store_->snapshot()) {
                checkpoint.language_states.push_back(
                    LanguageStateRecord{.address = address,
                                        .schema_id = "openocean.language_state.v2",
                                        .type_id = "bytes",
                                        .digest = payload_digest(bytes),
                                        .inline_bytes = bytes});
            }
        }
        result.status = write_simulation_checkpoint(options.checkpoint_path, checkpoint);
        if (!result.status.ok()) {
            result.simulation.state = SimulationRunState::kFailed;
            snapshot_session.write(result);
            return result;
        }
        result.simulation.checkpoint_path = options.checkpoint_path;
        trace::TraceEvent checkpoint_event;
        checkpoint_event.channel = trace::TraceChannel::kScheduler;
        checkpoint_event.importance = trace::TraceImportance::kAuditCritical;
        checkpoint_event.name = "simulation.checkpoint.written";
        checkpoint_event.attributes.emplace("path", options.checkpoint_path.string());
        checkpoint_event.attributes.emplace("time_ns", std::to_string(checkpoint.current_time_ns));
        (void)context.record_trace_event(std::move(checkpoint_event));
    }
    if (options.status_sink) options.status_sink(result.simulation);

    for (auto& [_, executor] : stateful) {
        const auto status = executor->finalize();
        if (!status.ok() && result.status.ok()) result.status = status;
    }
    result.execution.total_tasks += activated_nodes.size();
    if (aggregate.state == SimulationRunState::kCompleted && result.status.ok()) {
        result.execution.succeeded += activated_nodes.size();
        result.execution.all_succeeded = true;
    } else if (aggregate.state == SimulationRunState::kPaused) {
        result.execution.paused += static_cast<std::size_t>(aggregate.pending_events);
        result.execution.all_succeeded = false;
    } else {
        result.execution.cancelled += static_cast<std::size_t>(aggregate.pending_events);
        result.execution.all_succeeded = false;
    }
    snapshot_session.write(result);
    return result;
}

}  // namespace openocean::simulation
