#include "openocean/runtime/hybrid_token_executor.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdint>
#include <limits>
#include <map>
#include <memory>
#include <nlohmann/json.hpp>
#include <optional>
#include <queue>
#include <set>
#include <string>
#include <string_view>
#include <tuple>
#include <unordered_map>
#include <utility>
#include <vector>

#include "openocean/cache/fingerprint.hpp"
#include "openocean/diagnostics/diagnostic.hpp"
#include "openocean/identity/execution_identity.hpp"
#include "openocean/io/json.hpp"
#include "openocean/provenance/provenance_writer.hpp"
#include "openocean/provenance/run_snapshot.hpp"
#include "openocean/runtime/blueprint_language_runtime.hpp"
#include "openocean/runtime/execution_context.hpp"
#include "openocean/runtime/hybrid_checkpoint.hpp"
#include "openocean/runtime/node_activation_engine.hpp"
#include "openocean/runtime/run_context.hpp"
#include "openocean/versioning/version_lock.hpp"

namespace openocean::runtime {
namespace {

constexpr std::uint64_t kMaxTokenActivations = 1'000'000;

provenance::RunOutcome snapshot_outcome(const ExecutionResult& result) noexcept {
    if (result.failed > 0) return provenance::RunOutcome::kFailed;
    if (result.cancelled > 0) return provenance::RunOutcome::kCancelled;
    if (result.paused > 0) return provenance::RunOutcome::kPaused;
    if (result.completed_with_recovery) {
        return provenance::RunOutcome::kCompletedWithRecovery;
    }
    if (result.all_succeeded) return provenance::RunOutcome::kSucceeded;
    return provenance::RunOutcome::kUnknown;
}

void append_control_facts(const blueprint::ControlSpec& control,
                          std::map<std::string, std::string>& attributes) {
    if (control.empty()) return;
    attributes["control.kind"] = std::string(blueprint::to_string(control.kind));
    attributes["control.version"] = std::to_string(control.version);
    if (control.max_iterations > 0) {
        attributes["control.max_iterations"] = std::to_string(control.max_iterations);
    }
    if (control.max_elapsed_ms > 0) {
        attributes["control.max_elapsed_ms"] = std::to_string(control.max_elapsed_ms);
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
}

class HybridSnapshotSession {
public:
    HybridSnapshotSession(RunContext& context, const compiler::ExecutionPlan& plan)
        : context_(context), plan_(plan), enabled_(context.run_snapshot_enabled()) {
        if (!enabled_) return;
        original_sink_ = context_.event_sink();
        builder_ = std::make_unique<provenance::RunSnapshotBuilder>(context_.run_id(),
                                                                    plan_.graph_id, plan_.id);
        builder_->set_workflow_name(context_.workflow_name());
        context_.set_event_sink([this](const ExecutionEvent& event) {
            if (builder_) builder_->record_event(event);
            if (original_sink_) original_sink_(event);
        });
    }

    ~HybridSnapshotSession() {
        if (enabled_) context_.set_event_sink(std::move(original_sink_));
    }

    void write(const ExecutionResult& result,
               const std::optional<HybridExecutionCheckpoint>& checkpoint) {
        if (!enabled_ || !builder_) return;
        std::string checkpoint_name;
        std::string checkpoint_digest;
        Status checkpoint_status = Status::Ok();
        if (result.paused > 0 && checkpoint.has_value()) {
            checkpoint_name =
                context_.run_snapshot_path().filename().string() + ".hybrid_checkpoint.json";
            const auto checkpoint_path =
                context_.run_snapshot_path().parent_path() / checkpoint_name;
            checkpoint_status = write_hybrid_checkpoint(checkpoint_path, *checkpoint);
            if (checkpoint_status.ok()) {
                auto serialized = serialize_hybrid_checkpoint(*checkpoint);
                if (serialized.ok()) {
                    auto parsed = parse_hybrid_checkpoint(serialized.value());
                    if (parsed.ok()) checkpoint_digest = parsed.value().payload_digest;
                }
            } else {
                context_.diagnostic_sink().emit(
                    diagnostics::Diagnostic::from_status(checkpoint_status, context_.run_id()));
            }
        }
        const auto trace_status = context_.finalize_trace();
        builder_->record_diagnostics(context_.diagnostic_sink());
        auto snapshot = builder_->finish(snapshot_outcome(result));
        snapshot.attributes["plan_version"] = std::to_string(plan_.version);
        snapshot.attributes["execution_model"] =
            std::string(blueprint::to_string(plan_.execution_model));
        snapshot.attributes["context_schema_version"] =
            std::to_string(plan_.context_schema_version);
        snapshot.attributes["control.successor_count"] =
            std::to_string(plan_.control_flow.successors.size());
        snapshot.attributes["control.loop_count"] = std::to_string(plan_.control_flow.loops.size());
        snapshot.attributes["control.parallel_group_count"] =
            std::to_string(plan_.control_flow.parallel_groups.size());
        snapshot.attributes["control.outcome_route_count"] =
            std::to_string(plan_.control_flow.outcome_routes.size());
        snapshot.attributes["control.policy.version"] =
            std::to_string(plan_.control_policy.version);
        snapshot.attributes["control.policy.unhandled_failure"] =
            std::string(blueprint::to_string(plan_.control_policy.unhandled_failure));
        snapshot.attributes["control.skipped_count"] = std::to_string(result.skipped_by_control);
        snapshot.attributes["control.handled_failure_count"] =
            std::to_string(result.handled_failures);
        if (!plan_.language.empty()) {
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
        if (result.paused > 0) {
            snapshot.attributes["lifecycle.state"] = "paused";
            snapshot.attributes["checkpoint.id"] = context_.pause_checkpoint_id();
            snapshot.attributes["checkpoint.resumable"] =
                checkpoint_status.ok() && !checkpoint_digest.empty() ? "true" : "false";
            if (!checkpoint_name.empty()) {
                snapshot.attributes["checkpoint.hybrid.path"] = checkpoint_name;
            }
            if (!checkpoint_digest.empty()) {
                snapshot.attributes["checkpoint.hybrid.digest"] = checkpoint_digest;
            }
            if (checkpoint.has_value()) {
                snapshot.attributes["checkpoint.hybrid.pending_tokens"] =
                    std::to_string(checkpoint->pending_tokens.size());
                snapshot.attributes["checkpoint.hybrid.loop_frames"] =
                    std::to_string(checkpoint->loops.size());
                snapshot.attributes["checkpoint.hybrid.context_schema_version"] =
                    std::to_string(checkpoint->context_schema_version);
            }
        }
        if (!plan_.blueprint_digest.empty()) {
            snapshot.attributes["blueprint.format_version"] = "2";
            snapshot.attributes["blueprint.revision"] = std::to_string(plan_.blueprint_revision);
            snapshot.attributes["blueprint.execution_digest"] = plan_.blueprint_digest;
            snapshot.attributes["blueprint.content_digest"] =
                plan_.blueprint_authoring_digest.empty() ? plan_.blueprint_digest
                                                         : plan_.blueprint_authoring_digest;
        }
        const auto fingerprint = cache::fingerprint_execution_plan(plan_);
        if (fingerprint.ok()) {
            snapshot.attributes["plan_digest"] = fingerprint.value().to_hex();
        } else {
            snapshot.attributes["plan_digest_error"] = fingerprint.status().message();
        }
        const auto locks =
            versioning::make_version_locks(plan_).to_snapshot_attributes("version_lock");
        snapshot.attributes.insert(locks.begin(), locks.end());
        if (const auto trace = context_.trace_summary(); trace.has_value()) {
            snapshot.attributes["trace.format_version"] = std::to_string(trace->format_version);
            snapshot.attributes["trace.path"] = trace->output_path.string();
            snapshot.attributes["trace.payload_digest"] = trace->payload_digest;
            snapshot.attributes["trace.event_count"] = std::to_string(trace->event_count);
        } else if (!trace_status.ok()) {
            snapshot.attributes["trace.error"] = trace_status.message();
        }

        const auto provenance = context_.all_node_provenance_attributes();
        if (result.paused > 0) {
            for (const auto& node : plan_.nodes) {
                const auto existing = std::find_if(
                    snapshot.nodes.begin(), snapshot.nodes.end(),
                    [&](const auto& record) { return record.node_id == node.node_id; });
                if (existing != snapshot.nodes.end()) continue;
                provenance::NodeExecutionRecord pending;
                pending.node_id = node.node_id;
                pending.manifest_node_id = node.manifest_node_id;
                pending.plugin_id = node.plugin_id;
                pending.node_name = node.manifest_node_id;
                pending.attributes["lifecycle.state"] = "pending_after_pause";
                snapshot.nodes.push_back(std::move(pending));
            }
        }
        for (auto& record : snapshot.nodes) {
            const auto plan_node = std::find_if(
                plan_.nodes.begin(), plan_.nodes.end(),
                [&](const auto& candidate) { return candidate.node_id == record.node_id; });
            if (plan_node != plan_.nodes.end() && !plan_node->configuration_digest.empty()) {
                record.attributes["configuration_digest"] = plan_node->configuration_digest;
            }
            if (plan_node != plan_.nodes.end()) {
                append_control_facts(plan_node->control, record.attributes);
            }
            if (const auto facts = provenance.find(record.node_id); facts != provenance.end()) {
                record.attributes.insert(facts->second.begin(), facts->second.end());
            }
            if (record.skipped_by_control) {
                record.attributes["lifecycle.state"] = "skipped_by_control";
            } else if (record.failed) {
                record.attributes["lifecycle.state"] =
                    record.failure_handled ? "failed_recovered" : "failed";
            } else if (record.cancelled) {
                record.attributes["lifecycle.state"] = "cancelled";
            } else if (record.completed) {
                record.attributes["lifecycle.state"] = "succeeded";
            }
        }

        provenance::ProvenanceWriter writer;
        context_.set_last_run_snapshot_status(
            writer.write_json(snapshot, context_.run_snapshot_path()));
    }

private:
    RunContext& context_;
    const compiler::ExecutionPlan& plan_;
    bool enabled_ = false;
    RunContext::EventSink original_sink_;
    std::unique_ptr<provenance::RunSnapshotBuilder> builder_;
};

struct TokenLater {
    bool operator()(const ExecutionToken& lhs, const ExecutionToken& rhs) const noexcept {
        const auto lhs_time = lhs.simulation_time_ns.value_or(0);
        const auto rhs_time = rhs.simulation_time_ns.value_or(0);
        return std::tie(lhs_time, lhs.priority, lhs.sequence) >
               std::tie(rhs_time, rhs.priority, rhs.sequence);
    }
};

const compiler::PlanNode* find_node(const compiler::ExecutionPlan& plan,
                                    std::string_view node_id) noexcept {
    const auto it =
        std::find_if(plan.nodes.begin(), plan.nodes.end(),
                     [node_id](const compiler::PlanNode& node) { return node.node_id == node_id; });
    return it == plan.nodes.end() ? nullptr : &*it;
}

std::vector<const compiler::CompiledControlSuccessor*> successors_for(
    const compiler::ExecutionPlan& plan, std::string_view node_id,
    std::optional<std::string_view> source_pin = std::nullopt) {
    std::vector<const compiler::CompiledControlSuccessor*> values;
    for (const auto& successor : plan.control_flow.successors) {
        if (successor.source_node_id != node_id) continue;
        if (source_pin.has_value() && successor.source_pin_id != *source_pin) continue;
        values.push_back(&successor);
    }
    std::sort(values.begin(), values.end(), [](const auto* lhs, const auto* rhs) {
        return std::tie(lhs->source_pin_id, lhs->edge_id, lhs->target_node_id) <
               std::tie(rhs->source_pin_id, rhs->edge_id, rhs->target_node_id);
    });
    return values;
}

const compiler::CompiledOutcomeRoute* outcome_route_for(const compiler::ExecutionPlan& plan,
                                                        std::string_view node_id,
                                                        std::string_view source_pin) noexcept {
    const auto it = std::find_if(
        plan.control_flow.outcome_routes.begin(), plan.control_flow.outcome_routes.end(),
        [&](const compiler::CompiledOutcomeRoute& route) {
            return route.source_node_id == node_id && route.source_pin_id == source_pin;
        });
    return it == plan.control_flow.outcome_routes.end() ? nullptr : &*it;
}

const compiler::CompiledParallelGroup* parallel_group_for_fork(
    const compiler::ExecutionPlan& plan, std::string_view node_id) noexcept {
    const auto it = std::find_if(plan.control_flow.parallel_groups.begin(),
                                 plan.control_flow.parallel_groups.end(), [&](const auto& group) {
        return group.fork_node_id == node_id;
    });
    return it == plan.control_flow.parallel_groups.end() ? nullptr : &*it;
}

const compiler::CompiledParallelGroup* parallel_group_for_join(
    const compiler::ExecutionPlan& plan, std::string_view node_id) noexcept {
    const auto it = std::find_if(plan.control_flow.parallel_groups.begin(),
                                 plan.control_flow.parallel_groups.end(), [&](const auto& group) {
        return group.join_node_id == node_id;
    });
    return it == plan.control_flow.parallel_groups.end() ? nullptr : &*it;
}

Status runtime_error(const compiler::PlanNode* node, std::string message) noexcept {
    return Status::Error(ErrorCode::kRuntimeError, std::move(message),
                         "runtime.hybrid_token_executor",
                         node == nullptr ? std::string{} : node->node_id, {}, {},
                         "Validate the hybrid control-flow graph before running it.");
}

void emit_failure(RunContext& context, const compiler::PlanNode* node, const Status& status) {
    context.diagnostic_sink().emit(diagnostics::Diagnostic::from_status(
        status, context.run_id(), node == nullptr ? std::string{} : node->node_id));
}

std::optional<RunContext::DataPayload> resolve_data(const RunContext& context,
                                                    ContextAddress address,
                                                    const std::string& node_id,
                                                    const compiler::PlanPinContract& pin) {
    std::optional<ContextAddress> cursor = std::move(address);
    while (cursor.has_value()) {
        if (context.has_data(*cursor, node_id, pin.pin_id, pin.schema_id, pin.type_id)) {
            return context.get_data(*cursor, node_id, pin.pin_id, pin.schema_id, pin.type_id);
        }
        cursor = cursor->parent();
    }
    return std::nullopt;
}

Result<bool> parse_boolean(const RunContext::DataPayload& payload) noexcept {
    if (payload.size() == 1 && (payload.front() == 0U || payload.front() == 1U)) {
        return Result<bool>::Ok(payload.front() == 1U);
    }
    if (payload.empty() || payload.size() > 32) {
        return Result<bool>::Error(Status::Error(
            ErrorCode::kTypeMismatch, "Branch condition is not a bounded boolean payload"));
    }
    try {
        std::string text(payload.begin(), payload.end());
        text.erase(text.begin(), std::find_if(text.begin(), text.end(), [](unsigned char value) {
                       return std::isspace(value) == 0;
                   }));
        text.erase(std::find_if(text.rbegin(), text.rend(),
                                [](unsigned char value) { return std::isspace(value) == 0; })
                       .base(),
                   text.end());
        if (text == "1") return Result<bool>::Ok(true);
        if (text == "0") return Result<bool>::Ok(false);
        const auto value = io::parse_json_or_throw(text);
        if (!value.is_boolean()) {
            return Result<bool>::Error(Status::Error(
                ErrorCode::kTypeMismatch, "Branch condition JSON value must be boolean"));
        }
        return Result<bool>::Ok(value.get<bool>());
    } catch (const std::exception&) {
        return Result<bool>::Error(Status::Error(
            ErrorCode::kParseError, "Branch condition payload is not valid boolean JSON"));
    }
}

class HybridRuntime {
public:
    HybridRuntime(const compiler::ExecutionPlan& plan, RunContext& context,
                  const NodeExecutorRegistry* nodes,
                  const ContractAdapterExecutorRegistry* adapters,
                  BlueprintLanguageRuntime* language_runtime,
                  const HybridExecutionCheckpoint* checkpoint = nullptr,
                  const HybridCallCompletion* completion = nullptr, bool yield_calls = false,
                  bool run_events = true, const HybridPlanProjection* projection = nullptr)
        : plan_(plan),
          context_(context),
          activation_engine_(nodes, adapters, language_runtime),
          initial_checkpoint_(checkpoint),
          completion_(completion),
          yield_calls_(yield_calls),
          run_events_(run_events),
          projection_(projection) {}

    [[nodiscard]] std::string runtime_node_id(std::string_view source_id) const {
        return projection_ && projection_->runtime_node_id ? projection_->runtime_node_id(source_id)
                                                           : std::string(source_id);
    }

    [[nodiscard]] std::string source_node_id(std::string_view runtime_id) const {
        return projection_ && projection_->source_node_id ? projection_->source_node_id(runtime_id)
                                                          : std::string(runtime_id);
    }

    [[nodiscard]] const compiler::PlanNode* find_runtime_node(
        std::string_view runtime_id) const noexcept {
        return find_node(plan_, source_node_id(runtime_id));
    }

    [[nodiscard]] compiler::PlanNode project_node(const compiler::PlanNode& source) const {
        auto node = source;
        node.node_id = runtime_node_id(source.node_id);
        return node;
    }

    [[nodiscard]] compiler::ExecutionPlan activation_plan(const compiler::PlanNode& source) const {
        compiler::ExecutionPlan plan;
        plan.id = plan_.id;
        plan.graph_id = plan_.graph_id;
        plan.version = plan_.version;
        plan.blueprint_digest = plan_.blueprint_digest;
        plan.context_schema_version = plan_.context_schema_version;
        plan.execution_model = plan_.execution_model;
        plan.language.root_asset_id = plan_.language.root_asset_id;
        plan.language.digest = plan_.language.digest;
        for (const auto& source_edge : plan_.edges) {
            if (source_edge.kind != blueprint::EdgeKind::kData ||
                source_edge.to_node_id != source.node_id)
                continue;
            auto edge = source_edge;
            edge.from_node_id = runtime_node_id(source_edge.from_node_id);
            edge.to_node_id = runtime_node_id(source_edge.to_node_id);
            plan.edges.push_back(std::move(edge));
        }
        return plan;
    }

    Status materialize_inputs(const compiler::PlanNode& source, const ContextAddress& context,
                              const ActivationId& activation_id) {
        auto node = project_node(source);
        auto plan = activation_plan(source);
        return activation_engine_.materialize_inputs(plan, node, context_, context, activation_id);
    }

    Status execute_node(const compiler::PlanNode& source, const ContextAddress& context,
                        const ActivationId& activation_id) {
        auto node = project_node(source);
        auto plan = activation_plan(source);
        return activation_engine_.execute(plan, node, context_, context, activation_id);
    }

    ExecutionResult run() {
        if (plan_.execution_model != blueprint::GraphExecutionModel::kHybridToken ||
            plan_.version < 4 || plan_.context_schema_version != 1) {
            fail(nullptr,
                 runtime_error(
                     nullptr,
                     "HybridTokenExecutor requires ExecutionPlan v4 and context schema v1"));
            finalize_node_states();
            return result_;
        }

        if (initial_checkpoint_ == nullptr ||
            initial_checkpoint_->source_run_id != context_.run_id())
            emit_run_event(ExecutionEvent::Type::kRunStarted, context_.workflow_name());
        const auto resume = context_.resume_checkpoint();
        if (initial_checkpoint_ != nullptr) {
            auto serialized = serialize_hybrid_checkpoint(*initial_checkpoint_);
            const auto restored = serialized.ok()
                                      ? restore_checkpoint(serialized.value(), "call-continuation")
                                      : serialized.status();
            if (!restored.ok()) {
                fail(nullptr, restored);
                finalize_node_states();
                return result_;
            }
        } else if (resume.has_value() && !resume->hybrid_checkpoint_json.empty()) {
            const auto restored =
                restore_checkpoint(resume->hybrid_checkpoint_json, resume->checkpoint_id);
            if (!restored.ok()) {
                fail(nullptr, restored);
                finalize_node_states();
                return result_;
            }
        } else {
            const auto* entry = find_node(plan_, plan_.control_flow.entry_node_id);
            if (entry == nullptr || entry->control.kind != blueprint::ControlNodeKind::kEntry) {
                fail(entry, runtime_error(entry, "Hybrid plan has no valid Flow.Entry node"));
                finalize_node_states();
                return result_;
            }

            ExecutionToken entry_token;
            entry_token.activation_id = next_activation_id(*entry);
            entry_token.context = ContextAddress::root();
            entry_token.target_node_id = runtime_node_id(entry->node_id);
            entry_token.sequence = next_sequence_++;
            queue_.push(std::move(entry_token));
        }
        if (pending_call_) {
            const auto token = *pending_call_;
            const auto* node = find_runtime_node(token.target_node_id);
            if (node == nullptr) {
                fail(nullptr, runtime_error(nullptr, "pending language call target is missing"));
            } else if (completion_ != nullptr) {
                pending_call_.reset();
                auto status = completion_->status;
                nested_recovery_ = nested_recovery_ || completion_->completed_with_recovery;
                if (status.ok()) {
                    const auto runtime_id = runtime_node_id(node->node_id);
                    ActivationContext transaction(context_, token.context, token.activation_id,
                                                  runtime_id);
                    for (const auto& pin : node->outputs) {
                        if (pin.kind != blueprint::PinKind::kData) continue;
                        const auto value = completion_->outputs.find(pin.pin_id);
                        if (value == completion_->outputs.end()) {
                            status = runtime_error(node, "language call omitted a declared output");
                            break;
                        }
                        transaction.put_data(pin.pin_id, pin.schema_id, pin.type_id, value->second);
                    }
                    if (status.ok())
                        status = transaction.commit();
                    else
                        transaction.rollback();
                    if (status.ok()) {
                        const auto attributes = context_.node_provenance_attributes(runtime_id);
                        context_.set_node_provenance_attribute(
                            runtime_id,
                            attributes.contains("language.frame_id") ? "language.child_frame_id"
                                                                     : "language.frame_id",
                            completion_->frame_id);
                    }
                }
                finish_activation(*node, token, status);
            } else {
                yield_language_call(*node, token, false);
            }
        }
        while (!queue_.empty() && !fatal_error_ && !cancelled_run_ && !call_request_) {
            if (context_.pause_requested()) {
                pause_run();
                break;
            }
            if (processed_tokens_ >= kMaxTokenActivations) {
                fail(nullptr,
                     runtime_error(nullptr, "Hybrid token activation budget was exceeded"));
                break;
            }
            if (context_.cancellation_token().is_cancelled()) {
                cancelled_run_ = true;
                break;
            }
            auto token = queue_.top();
            queue_.pop();
            ++processed_tokens_;
            activate(token);
        }
        if (call_request_) return result_;
        if (!fatal_error_ && !cancelled_run_ && !paused_run_ &&
            (!loop_states_.empty() || !parallel_join_states_.empty())) {
            fail(nullptr, runtime_error(nullptr,
                                        "Hybrid execution ended while structured control was "
                                        "waiting for a loop transfer or parallel branch"));
        }
        finalize_node_states();
        if (paused_run_) {
            emit_run_event(ExecutionEvent::Type::kRunPaused, context_.pause_reason());
        } else {
            if (cancelled_run_) {
                emit_run_event(ExecutionEvent::Type::kRunCancelled);
            } else if (fatal_error_) {
                emit_run_event(ExecutionEvent::Type::kRunFailed);
            } else {
                emit_run_event(ExecutionEvent::Type::kRunCompleted, result_.completed_with_recovery
                                                                        ? "completed_with_recovery"
                                                                        : std::string{});
            }
        }
        return result_;
    }

    [[nodiscard]] const std::optional<HybridExecutionCheckpoint>& checkpoint() const noexcept {
        return checkpoint_;
    }

    [[nodiscard]] const std::optional<HybridCallRequest>& call_request() const noexcept {
        return call_request_;
    }

private:
    void yield_language_call(const compiler::PlanNode& node, const ExecutionToken& token,
                             bool materialize = true) {
        if (materialize) {
            auto status = materialize_inputs(node, token.context, token.activation_id);
            if (!status.ok()) {
                fail(&node, status);
                return;
            }
        }
        HybridCallRequest request;
        request.target_asset_id = node.language.target_asset_id;
        request.node_id = runtime_node_id(node.node_id);
        for (const auto& pin : node.inputs) {
            if (pin.kind != blueprint::PinKind::kData) continue;
            auto value = resolve_data(context_, token.context, runtime_node_id(node.node_id), pin);
            if (value) request.inputs.emplace(pin.pin_id, std::move(*value));
        }
        pending_call_ = token;
        call_request_ = std::move(request);
        pause_run(true);
        if (fatal_error_) {
            call_request_.reset();
            pending_call_.reset();
        }
    }

    void activate(const ExecutionToken& token) {
        current_token_ = token;
        activation_loop_snapshot_ = loop_states_;
        const auto* node = find_runtime_node(token.target_node_id);
        if (node == nullptr) {
            fail(nullptr, runtime_error(nullptr, "Execution token targets an unknown node"));
            return;
        }
        emit_node_event(ExecutionEvent::Type::kTaskStarted, *node);

        switch (node->control.kind) {
            case blueprint::ControlNodeKind::kEntry:
            case blueprint::ControlNodeKind::kSequence:
                enqueue_successors(*node, token.context);
                mark_succeeded(*node);
                return;
            case blueprint::ControlNodeKind::kIf:
                activate_branch(*node, token.context, token.activation_id);
                return;
            case blueprint::ControlNodeKind::kReturn: {
                if (call_request_) return;
                const auto materialized =
                    materialize_inputs(*node, token.context, token.activation_id + ":return");
                if (!materialized.ok()) {
                    fail(node, materialized);
                    return;
                }
                mark_succeeded(*node);
                return;
            }
            case blueprint::ControlNodeKind::kParallelFork:
                activate_parallel_fork(*node, token);
                return;
            case blueprint::ControlNodeKind::kParallelJoin:
                activate_parallel_join(*node, token);
                return;
            case blueprint::ControlNodeKind::kForEach:
            case blueprint::ControlNodeKind::kWhile:
                activate_loop(*node, token);
                return;
            case blueprint::ControlNodeKind::kContinue:
            case blueprint::ControlNodeKind::kBreak:
                enqueue_successors(*node, token.context);
                mark_succeeded(*node);
                return;
            case blueprint::ControlNodeKind::kPhi:
                activate_phi(*node, token.context);
                return;
            case blueprint::ControlNodeKind::kSubWorkflow:
            case blueprint::ControlNodeKind::kOptimizer:
                fail(node,
                     runtime_error(
                         node, "Legacy injected control nodes are forbidden in hybrid-token mode"));
                return;
            case blueprint::ControlNodeKind::kUnknown:
                fail(node, runtime_error(node, "Unknown Framework flow node"));
                return;
            case blueprint::ControlNodeKind::kNone:
                break;
        }

        if (node->activation_mode != blueprint::NodeActivationMode::kExecAction) {
            fail(node, runtime_error(node, "Pure data node received an execution token"));
            return;
        }
        const auto dependencies = evaluate_pure_dependencies(*node, token.context);
        if (!dependencies.ok()) {
            fail(node, dependencies);
            return;
        }
        if (call_request_) return;
        if (yield_calls_ && (node->language.kind == blueprint::LanguageNodeKind::kCall ||
                             node->language.kind == blueprint::LanguageNodeKind::kInterfaceCall)) {
            yield_language_call(*node, token);
            return;
        }
        auto status = execute_node(*node, token.context, token.activation_id);
        finish_activation(*node, token, status);
    }

    void finish_activation(const compiler::PlanNode& value, const ExecutionToken& token,
                           const Status& status) {
        const auto* node = &value;
        if (status.code() == ErrorCode::kCancelled) {
            cancelled_run_ = true;
            return;
        }
        if (!status.ok()) {
            std::string failure_pin = "failed";
            std::size_t typed_failures = 0;
            for (const auto& pin : node->outputs) {
                if (pin.kind == blueprint::PinKind::kExec &&
                    pin.exec.outcome_class == blueprint::ExecOutcomeClass::kFailure) {
                    failure_pin = pin.pin_id;
                    ++typed_failures;
                }
            }
            if (typed_failures > 1) {
                fail(node, runtime_error(node,
                                         "generic failure cannot choose between multiple declared "
                                         "failure outcomes"));
                return;
            }
            const auto* route = outcome_route_for(plan_, node->node_id, failure_pin);
            const auto failed_successors = successors_for(plan_, node->node_id, failure_pin);
            const bool explicit_recovery =
                route != nullptr
                    ? route->route_kind == compiler::OutcomeRouteKind::kExplicitSuccessor
                    : !failed_successors.empty();
            if (explicit_recovery) {
                const auto runtime_id = runtime_node_id(node->node_id);
                succeeded_nodes_.erase(runtime_id);
                resumed_nodes_.erase(runtime_id);
                handled_failed_nodes_.insert(runtime_id);
                emit_node_event(ExecutionEvent::Type::kTaskFailed, *node, status.message());
                context_.merge_node_provenance_attributes(
                    runtime_id, {
                                    {"control.failure.handled", "true"},
                                    {"control.failure.code", std::string(to_string(status.code()))},
                                    {"control.failure.outcome", failure_pin},
                                    {"control.failure.route", "explicit_successor"},
                                });
                context_.diagnostic_sink().emit(
                    diagnostics::Diagnostic::from_status(status, context_.run_id()));
                context_.diagnostic_sink().emit(diagnostics::Diagnostic::from_status(
                    Status::Error(status.code(),
                                  "Node failure was routed through its declared failure outlet",
                                  "runtime/hybrid_token_executor", runtime_node_id(node->node_id),
                                  failure_pin, {},
                                  "Inspect the original worker diagnostics and the failed branch"),
                    context_.run_id()));
                emit_outcome_event(*node, route, true, failure_pin);
                enqueue_successors(*node, token.context, std::nullopt, failure_pin);
                return;
            }
            const auto runtime_id = runtime_node_id(node->node_id);
            context_.merge_node_provenance_attributes(
                runtime_id, {
                                {"control.failure.handled", "false"},
                                {"control.failure.code", std::string(to_string(status.code()))},
                                {"control.failure.outcome", failure_pin},
                                {"control.failure.route", "graph_failed"},
                            });
            emit_outcome_event(*node, route, false, failure_pin);
            emit_graph_terminal_event(*node, status.message());
            fail(node, status);
            return;
        }
        if (node->activation_mode == blueprint::NodeActivationMode::kExecAction)
            enqueue_successors(*node, token.context, "failed");
        mark_succeeded(*node);
    }

    void activate_parallel_fork(const compiler::PlanNode& node, const ExecutionToken& token) {
        const auto* group = parallel_group_for_fork(plan_, node.node_id);
        if (group == nullptr || group->branch_ids.size() < 2U) {
            fail(&node, runtime_error(&node, "Flow.ParallelFork has no compiled parallel group"));
            return;
        }
        for (const auto& branch_id : group->branch_ids) {
            const auto successors = successors_for(plan_, node.node_id, branch_id);
            if (successors.size() != 1U) {
                fail(&node, runtime_error(&node,
                                          "Flow.ParallelFork branch has no unique successor"));
                return;
            }
            const auto branch_context = token.context.child(
                ContextSegmentKind::kBranch,
                context_component_identity("parallel_branch", {runtime_node_id(node.node_id),
                                                                branch_id}));
            if (!branch_context.ok()) {
                fail(&node, branch_context.status());
                return;
            }
            ExecutionToken branch;
            branch.activation_id = context_component_identity(
                "activation", {context_.run_id(), std::to_string(next_activation_sequence_++),
                               runtime_node_id(successors.front()->target_node_id)});
            branch.context = branch_context.value();
            branch.source_node_id = runtime_node_id(node.node_id);
            branch.source_exec_pin = branch_id;
            branch.target_node_id = runtime_node_id(successors.front()->target_node_id);
            branch.target_exec_pin = successors.front()->target_pin_id;
            branch.parallel_group_id = group->group_id;
            branch.parallel_branch_id = branch_id;
            branch.sequence = next_sequence_++;
            queue_.push(std::move(branch));
        }
        mark_succeeded(node);
    }

    void activate_parallel_join(const compiler::PlanNode& node, const ExecutionToken& token) {
        const auto* group = parallel_group_for_join(plan_, node.node_id);
        const auto parent = token.context.parent();
        if (group == nullptr || !parent.has_value() ||
            token.parallel_group_id != group->group_id || token.parallel_branch_id.empty() ||
            token.target_exec_pin != token.parallel_branch_id ||
            std::find(group->branch_ids.begin(), group->branch_ids.end(),
                      token.parallel_branch_id) == group->branch_ids.end()) {
            fail(&node, runtime_error(&node, "Flow.ParallelJoin received an invalid branch token"));
            return;
        }
        const ParallelJoinAddress key{group->group_id, *parent};
        auto& state = parallel_join_states_[key];
        if (!state.insert(token.parallel_branch_id).second) {
            fail(&node, runtime_error(&node, "Flow.ParallelJoin received a duplicate branch token"));
            return;
        }
        if (state.size() != group->branch_ids.size()) return;
        parallel_join_states_.erase(key);
        enqueue_successors(node, *parent);
        mark_succeeded(node);
    }

    void activate_branch(const compiler::PlanNode& node, const ContextAddress& context,
                         const ActivationId& activation_id) {
        const auto dependencies = evaluate_pure_dependencies(node, context);
        if (!dependencies.ok()) {
            fail(&node, dependencies);
            return;
        }
        if (call_request_) return;
        const auto materialized = materialize_inputs(node, context, activation_id + ":inputs");
        if (!materialized.ok()) {
            fail(&node, materialized);
            return;
        }
        const auto condition_pin = std::find_if(
            node.inputs.begin(), node.inputs.end(), [&](const compiler::PlanPinContract& pin) {
                return pin.pin_id == node.control.condition_pin_id &&
                       pin.kind == blueprint::PinKind::kData;
            });
        if (condition_pin == node.inputs.end()) {
            fail(&node, runtime_error(&node, "Flow.Branch condition pin is missing"));
            return;
        }
        const auto payload =
            resolve_data(context_, context, runtime_node_id(node.node_id), *condition_pin);
        if (!payload.has_value()) {
            fail(&node, runtime_error(&node, "Flow.Branch condition was not materialized"));
            return;
        }
        const auto condition = parse_boolean(*payload);
        if (!condition.ok()) {
            fail(&node, condition.status());
            return;
        }
        const std::string selected_pin = condition.value() ? "then" : "else";
        const auto branch_context = context.child(
            ContextSegmentKind::kBranch,
            context_component_identity("branch", {runtime_node_id(node.node_id), selected_pin}));
        if (!branch_context.ok()) {
            fail(&node, branch_context.status());
            return;
        }
        enqueue_successors(node, branch_context.value(), std::nullopt, selected_pin);
        mark_succeeded(node);
    }

    void activate_phi(const compiler::PlanNode& node, const ContextAddress& context) {
        const compiler::PlanEdge* selected_edge = nullptr;
        const compiler::PlanPinContract* selected_source_pin = nullptr;
        RunContext::DataPayload selected_payload;
        for (const auto& edge : plan_.edges) {
            if (edge.kind != blueprint::EdgeKind::kData || edge.to_node_id != node.node_id) {
                continue;
            }
            if (edge.connection.resolution != compiler::PlanConnectionResolution::kDirectBinding) {
                fail(&node, runtime_error(&node, "Flow.Phi v1 accepts only direct data bindings"));
                return;
            }
            const auto* source = find_node(plan_, edge.from_node_id);
            if (source == nullptr) {
                fail(&node, runtime_error(&node, "Flow.Phi source node is missing"));
                return;
            }
            const auto source_pin =
                std::find_if(source->outputs.begin(), source->outputs.end(), [&](const auto& pin) {
                    return pin.kind == blueprint::PinKind::kData && pin.pin_id == edge.from_pin_id;
                });
            if (source_pin == source->outputs.end()) {
                fail(&node, runtime_error(&node, "Flow.Phi source pin is missing"));
                return;
            }
            const auto source_runtime_id = runtime_node_id(source->node_id);
            if (!context_.has_data(context, source_runtime_id, source_pin->pin_id,
                                   source_pin->schema_id, source_pin->type_id)) {
                continue;
            }
            if (selected_edge != nullptr) {
                fail(&node,
                     runtime_error(&node,
                                   "Flow.Phi observed more than one value in the selected branch"));
                return;
            }
            selected_edge = &edge;
            selected_source_pin = &*source_pin;
            selected_payload = context_.get_data(context, source_runtime_id, source_pin->pin_id,
                                                 source_pin->schema_id, source_pin->type_id);
        }
        if (selected_edge == nullptr || selected_source_pin == nullptr) {
            fail(&node, runtime_error(&node, "Flow.Phi has no value from the selected branch"));
            return;
        }
        const auto output =
            std::find_if(node.outputs.begin(), node.outputs.end(),
                         [](const auto& pin) { return pin.kind == blueprint::PinKind::kData; });
        if (output == node.outputs.end() || output->schema_id != selected_source_pin->schema_id ||
            output->type_id != selected_source_pin->type_id) {
            fail(&node,
                 runtime_error(
                     &node, "Flow.Phi output contract does not match the selected branch value"));
            return;
        }
        auto merge_context = context;
        const auto& segments = context.segments();
        if (!segments.empty() && segments.back().kind == ContextSegmentKind::kBranch) {
            const auto parent = context.parent();
            if (!parent.has_value()) {
                fail(&node, runtime_error(&node, "Flow.Phi branch context has no parent"));
                return;
            }
            merge_context = *parent;
        }
        ActivationContext transaction(context_, merge_context, next_activation_id(node),
                                      runtime_node_id(node.node_id));
        transaction.put_data(output->pin_id, output->schema_id, output->type_id,
                             std::move(selected_payload));
        const auto committed = transaction.commit();
        if (!committed.ok()) {
            fail(&node, committed);
            return;
        }
        context_.merge_node_provenance_attributes(
            runtime_node_id(node.node_id),
            {
                {"control.phi.source_edge", selected_edge->edge_id},
                {"control.phi.branch_context", context.canonical()},
                {"control.phi.merge_context", merge_context.canonical()},
            });
        enqueue_successors(node, merge_context);
        mark_succeeded(node);
    }

    Status evaluate_pure_dependencies(const compiler::PlanNode& target,
                                      const ContextAddress& context,
                                      bool force_pure_sources = false) {
        std::set<std::string> visiting;
        for (const auto& edge : plan_.edges) {
            if (edge.kind != blueprint::EdgeKind::kData || edge.to_node_id != target.node_id) {
                continue;
            }
            const auto* source = find_node(plan_, edge.from_node_id);
            if (source == nullptr) return runtime_error(&target, "Data edge source is missing");
            const auto pin = std::find_if(source->outputs.begin(), source->outputs.end(),
                                          [&](const compiler::PlanPinContract& value) {
                                              return value.pin_id == edge.from_pin_id;
                                          });
            if (pin == source->outputs.end()) {
                return runtime_error(source, "Data edge source pin is missing");
            }
            if (!force_pure_sources &&
                resolve_data(context_, context, runtime_node_id(source->node_id), *pin)
                    .has_value()) {
                continue;
            }
            if (source->activation_mode != blueprint::NodeActivationMode::kPureData) {
                if (resolve_data(context_, context, runtime_node_id(source->node_id), *pin)
                        .has_value())
                    continue;
                return runtime_error(
                    source, "Action data dependency has not been activated before it is consumed");
            }
            auto status = evaluate_pure_node(*source, context, visiting);
            if (!status.ok()) return status;
            if (call_request_) return Status::Ok();
        }
        return Status::Ok();
    }

    Status evaluate_pure_node(const compiler::PlanNode& node, const ContextAddress& context,
                              std::set<std::string>& visiting) {
        if (node.activation_mode != blueprint::NodeActivationMode::kPureData) {
            return runtime_error(
                &node, "Action data dependency has not been activated before it is consumed");
        }
        const bool language_call =
            node.language.kind == blueprint::LanguageNodeKind::kCall ||
            node.language.kind == blueprint::LanguageNodeKind::kInterfaceCall;
        if (language_call &&
            std::all_of(node.outputs.begin(), node.outputs.end(), [&](const auto& pin) {
                return pin.kind != blueprint::PinKind::kData ||
                       context_.has_data(context, runtime_node_id(node.node_id), pin.pin_id,
                                         pin.schema_id, pin.type_id);
            }))
            return Status::Ok();
        if (!visiting.insert(node.node_id).second) {
            return runtime_error(&node, "Pure data dependency cycle detected at runtime");
        }
        for (const auto& edge : plan_.edges) {
            if (edge.kind != blueprint::EdgeKind::kData || edge.to_node_id != node.node_id)
                continue;
            const auto* source = find_node(plan_, edge.from_node_id);
            if (source == nullptr) {
                visiting.erase(node.node_id);
                return runtime_error(&node, "Pure data dependency source is missing");
            }
            auto status = evaluate_pure_node(*source, context, visiting);
            if (!status.ok() || call_request_) {
                visiting.erase(node.node_id);
                return status;
            }
        }
        if (call_request_) {
            visiting.erase(node.node_id);
            return Status::Ok();
        }
        if (yield_calls_ && (node.language.kind == blueprint::LanguageNodeKind::kCall ||
                             node.language.kind == blueprint::LanguageNodeKind::kInterfaceCall)) {
            ExecutionToken token;
            token.activation_id = next_activation_id(node);
            token.context = context;
            token.target_node_id = runtime_node_id(node.node_id);
            token.sequence = next_sequence_++;
            if (current_token_) {
                queue_.push(*current_token_);
                loop_states_ = activation_loop_snapshot_;
            }
            yield_language_call(node, token);
            visiting.erase(node.node_id);
            return Status::Ok();
        }
        emit_node_event(ExecutionEvent::Type::kTaskStarted, node);
        auto status = execute_node(node, context, next_activation_id(node));
        visiting.erase(node.node_id);
        if (status.ok()) {
            const auto attributes =
                context_.node_provenance_attributes(runtime_node_id(node.node_id));
            const auto cache_hit = attributes.find("runtime.cache.hit");
            if (cache_hit != attributes.end() && cache_hit->second == "true") {
                mark_cache_hit(node);
            } else {
                mark_succeeded(node);
            }
        }
        return status;
    }

    struct LoopState {
        ContextAddress parent = ContextAddress::root();
        nlohmann::json items = nlohmann::json::array();
        std::uint64_t index = 0;
        std::chrono::steady_clock::time_point started = std::chrono::steady_clock::now();
    };

    Status restore_checkpoint(std::string_view json_text, const std::string& checkpoint_id) {
        auto parsed = parse_hybrid_checkpoint(json_text);
        if (!parsed.ok()) return parsed.status();
        auto checkpoint = std::move(parsed).value();
        const auto plan_digest = cache::fingerprint_execution_plan(plan_);
        if (!plan_digest.ok()) return plan_digest.status();
        if (checkpoint.context_schema_version != plan_.context_schema_version ||
            checkpoint.plan_id != plan_.id ||
            checkpoint.plan_digest != plan_digest.value().to_hex() ||
            checkpoint.blueprint_digest != plan_.blueprint_digest ||
            checkpoint.version_lock_digest != hybrid_version_lock_digest(plan_)) {
            return runtime_error(nullptr,
                                 "Hybrid checkpoint does not match plan, Blueprint, version lock, "
                                 "or context schema");
        }
        std::vector<std::string> owned_nodes;
        owned_nodes.reserve(plan_.nodes.size());
        for (const auto& node : plan_.nodes) owned_nodes.push_back(runtime_node_id(node.node_id));
        auto restored_data =
            context_.restore_node_checkpoint_data(owned_nodes, std::move(checkpoint.scoped_data));
        if (!restored_data.ok()) return restored_data;

        next_sequence_ = checkpoint.next_sequence;
        next_activation_sequence_ = checkpoint.next_activation_sequence;
        processed_tokens_ = checkpoint.processed_tokens;
        nested_recovery_ = checkpoint.nested_recovery;
        for (auto& token : checkpoint.pending_tokens) {
            if (checkpoint.source_run_id != context_.run_id())
                token.activation_id = context_component_identity(
                    "activation", {context_.run_id(), std::to_string(next_activation_sequence_++),
                                   token.target_node_id});
            queue_.push(std::move(token));
        }
        pending_call_ = checkpoint.pending_call;
        if (pending_call_ && checkpoint.source_run_id != context_.run_id())
            pending_call_->activation_id = context_component_identity(
                "activation", {context_.run_id(), std::to_string(next_activation_sequence_++),
                               pending_call_->target_node_id});
        restored_language_checkpoint_ = checkpoint.language_checkpoint_json;
        if (queue_.empty() && !pending_call_) {
            return runtime_error(nullptr, "Hybrid checkpoint has no pending execution token");
        }
        const auto now = std::chrono::steady_clock::now();
        for (auto& loop : checkpoint.loops) {
            LoopState state;
            state.parent = std::move(loop.parent);
            state.index = loop.index;
            state.started = now - std::chrono::milliseconds(loop.elapsed_ms);
            if (!loop.items.is_array())
                return runtime_error(nullptr, "Hybrid checkpoint loop items must be an array");
            state.items = std::move(loop.items);
            if (!loop_states_.emplace(loop_key_by_id(loop.node_id, state.parent), std::move(state))
                     .second) {
                return runtime_error(nullptr, "Hybrid checkpoint contains duplicate loop state");
            }
        }
        for (auto& join : checkpoint.parallel_joins) {
            if (!parallel_join_states_
                     .emplace(ParallelJoinAddress{std::move(join.group_id),
                                                  std::move(join.parent)},
                              std::set<std::string>(join.arrived_branch_ids.begin(),
                                                    join.arrived_branch_ids.end()))
                     .second) {
                return runtime_error(nullptr,
                                     "Hybrid checkpoint contains duplicate parallel join state");
            }
        }
        for (const auto& node_id : checkpoint.succeeded_nodes) {
            const auto* node = find_runtime_node(node_id);
            if (node == nullptr) {
                return runtime_error(nullptr,
                                     "Hybrid checkpoint references an unknown succeeded node");
            }
            if (initial_checkpoint_ != nullptr && checkpoint.source_run_id == context_.run_id()) {
                succeeded_nodes_.insert(node_id);
            } else {
                resumed_nodes_.insert(node_id);
                emit_node_event(ExecutionEvent::Type::kTaskSkippedByResume, *node, checkpoint_id);
            }
        }
        for (const auto& node_id : checkpoint.handled_failure_nodes) {
            const auto* node = find_runtime_node(node_id);
            if (node == nullptr) {
                return runtime_error(
                    nullptr, "Hybrid checkpoint references an unknown handled-failure node");
            }
            handled_failed_nodes_.insert(node_id);
            context_.merge_node_provenance_attributes(
                node_id, {
                             {"control.failure.handled", "true"},
                             {"control.failure.route", "explicit_successor"},
                             {"resume.skipped", "true"},
                         });
            if (initial_checkpoint_ == nullptr || checkpoint.source_run_id != context_.run_id()) {
                std::string failure_pin = "failed";
                for (const auto& pin : node->outputs)
                    if (pin.kind == blueprint::PinKind::kExec &&
                        pin.exec.outcome_class == blueprint::ExecOutcomeClass::kFailure)
                        failure_pin = pin.pin_id;
                emit_node_event(ExecutionEvent::Type::kTaskFailed, *node,
                                "restored handled failure from checkpoint");
                emit_outcome_event(*node,
                                   outcome_route_for(plan_, source_node_id(node_id), failure_pin),
                                   true, failure_pin);
            }
        }
        return Status::Ok();
    }

    LoopAddress loop_key_by_id(std::string_view node_id, const ContextAddress& parent) const {
        return {parent, contracts::NodeId(std::string(node_id))};
    }

    void pause_run(bool for_call = false) {
        HybridExecutionCheckpoint checkpoint;
        checkpoint.context_schema_version = plan_.context_schema_version;
        checkpoint.source_run_id = context_.run_id();
        checkpoint.plan_id = plan_.id;
        const auto plan_digest = cache::fingerprint_execution_plan(plan_);
        if (!plan_digest.ok()) {
            fail(nullptr, plan_digest.status());
            return;
        }
        checkpoint.plan_digest = plan_digest.value().to_hex();
        checkpoint.blueprint_digest = plan_.blueprint_digest;
        checkpoint.version_lock_digest = hybrid_version_lock_digest(plan_);
        checkpoint.next_sequence = next_sequence_;
        checkpoint.next_activation_sequence = next_activation_sequence_;
        checkpoint.processed_tokens = processed_tokens_;
        checkpoint.nested_recovery = nested_recovery_;
        auto queue_copy = queue_;
        while (!queue_copy.empty()) {
            checkpoint.pending_tokens.push_back(queue_copy.top());
            queue_copy.pop();
        }
        const auto now = std::chrono::steady_clock::now();
        for (const auto& [key, state] : loop_states_) {
            const auto& node_id = key.node_id.value();
            const auto elapsed =
                std::chrono::duration_cast<std::chrono::milliseconds>(now - state.started);
            checkpoint.loops.push_back(
                {node_id, state.parent, state.items, state.index,
                 static_cast<std::uint64_t>(std::max<std::int64_t>(0, elapsed.count()))});
        }
        for (const auto& [key, branches] : parallel_join_states_) {
            checkpoint.parallel_joins.push_back(
                {key.first, key.second,
                 std::vector<std::string>(branches.begin(), branches.end())});
        }
        checkpoint.pending_call = pending_call_;
        checkpoint.language_checkpoint_json = restored_language_checkpoint_;
        std::vector<std::string> owned_nodes;
        owned_nodes.reserve(plan_.nodes.size());
        for (const auto& node : plan_.nodes) owned_nodes.push_back(runtime_node_id(node.node_id));
        checkpoint.scoped_data = context_.checkpoint_node_data(owned_nodes);
        checkpoint.succeeded_nodes.assign(resumed_nodes_.begin(), resumed_nodes_.end());
        checkpoint.succeeded_nodes.insert(checkpoint.succeeded_nodes.end(),
                                          succeeded_nodes_.begin(), succeeded_nodes_.end());
        checkpoint.handled_failure_nodes.assign(handled_failed_nodes_.begin(),
                                                handled_failed_nodes_.end());
        checkpoint_ = std::move(checkpoint);
        if (for_call) return;
        paused_run_ = true;
        const auto checkpoint_id = context_.run_id() + ".hybrid.pause";
        context_.mark_paused(checkpoint_id);
    }

    LoopAddress loop_key(const compiler::PlanNode& node, const ContextAddress& parent) const {
        return loop_key_by_id(runtime_node_id(node.node_id), parent);
    }

    std::map<LoopAddress, LoopState>::iterator find_loop_state(const compiler::PlanNode& node,
                                                               ContextAddress address) {
        std::optional<ContextAddress> cursor = std::move(address);
        while (cursor.has_value()) {
            const auto it = loop_states_.find(loop_key(node, *cursor));
            if (it != loop_states_.end()) return it;
            cursor = cursor->parent();
        }
        return loop_states_.end();
    }

    const compiler::PlanPinContract* data_pin(const compiler::PlanNode& node,
                                              std::string_view pin_id, bool output) const noexcept {
        const auto& pins = output ? node.outputs : node.inputs;
        const auto it = std::find_if(pins.begin(), pins.end(), [pin_id](const auto& pin) {
            return pin.kind == blueprint::PinKind::kData && pin.pin_id == pin_id;
        });
        return it == pins.end() ? nullptr : &*it;
    }

    void activate_loop(const compiler::PlanNode& node, const ExecutionToken& token) {
        auto state_it = find_loop_state(node, token.context);
        if (token.target_exec_pin == "break") {
            if (state_it == loop_states_.end()) {
                fail(&node, runtime_error(&node, "Break reached an inactive loop"));
                return;
            }
            const auto parent = state_it->second.parent;
            loop_states_.erase(state_it);
            enqueue_successors(node, parent, std::nullopt, "completed");
            mark_succeeded(node);
            return;
        }

        if (token.target_exec_pin == "continue") {
            if (state_it == loop_states_.end()) {
                fail(&node, runtime_error(&node, "Continue reached an inactive loop"));
                return;
            }
            ++state_it->second.index;
        } else {
            if (state_it != loop_states_.end()) {
                fail(&node, runtime_error(&node, "Loop received a second entry while active"));
                return;
            }
            LoopState state;
            state.parent = token.context;
            state.started = std::chrono::steady_clock::now();
            if (node.control.kind == blueprint::ControlNodeKind::kForEach) {
                const auto dependencies = evaluate_pure_dependencies(node, token.context);
                if (!dependencies.ok()) {
                    fail(&node, dependencies);
                    return;
                }
                if (call_request_) return;
                const auto materialized =
                    materialize_inputs(node, token.context, token.activation_id + ":inputs");
                if (!materialized.ok()) {
                    fail(&node, materialized);
                    return;
                }
                const auto* items_pin = data_pin(node, node.control.parameter_pin_id, false);
                if (items_pin == nullptr) {
                    fail(&node, runtime_error(&node, "Flow.ForEach items pin is missing"));
                    return;
                }
                const auto payload = resolve_data(context_, token.context,
                                                  runtime_node_id(node.node_id), *items_pin);
                if (!payload.has_value()) {
                    fail(&node, runtime_error(&node, "Flow.ForEach items were not materialized"));
                    return;
                }
                try {
                    state.items =
                        io::parse_json_or_throw(std::string(payload->begin(), payload->end()));
                } catch (const std::exception&) {
                    fail(&node, runtime_error(&node, "Flow.ForEach items must be valid JSON"));
                    return;
                }
                if (!state.items.is_array()) {
                    fail(&node, runtime_error(&node, "Flow.ForEach items must be a JSON array"));
                    return;
                }
                if (state.items.size() > node.control.max_iterations) {
                    fail(&node,
                         runtime_error(&node, "Flow.ForEach item count exceeds max_iterations"));
                    return;
                }
            }
            state_it = loop_states_.emplace(loop_key(node, state.parent), std::move(state)).first;
        }

        if (loop_limit_exceeded(node, state_it->second)) {
            loop_states_.erase(state_it);
            fail(&node, runtime_error(&node, "Loop execution budget was exceeded"));
            return;
        }
        if (node.control.kind == blueprint::ControlNodeKind::kForEach) {
            activate_foreach_iteration(node, state_it);
        } else {
            activate_while_iteration(node, state_it);
        }
    }

    bool loop_limit_exceeded(const compiler::PlanNode& node, const LoopState& state) const {
        if (node.control.max_iterations == 0 || node.control.max_elapsed_ms == 0) return true;
        const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - state.started);
        return elapsed.count() > static_cast<std::int64_t>(node.control.max_elapsed_ms);
    }

    void activate_foreach_iteration(const compiler::PlanNode& node,
                                    std::map<LoopAddress, LoopState>::iterator state_it) {
        if (state_it->second.index >= state_it->second.items.size()) {
            const auto parent = state_it->second.parent;
            loop_states_.erase(state_it);
            enqueue_successors(node, parent, std::nullopt, "completed");
            mark_succeeded(node);
            return;
        }
        const auto iteration = state_it->second.parent.child(
            ContextSegmentKind::kLoopIteration,
            context_component_identity("iteration", {runtime_node_id(node.node_id),
                                                     std::to_string(state_it->second.index)}));
        if (!iteration.ok()) {
            fail(&node, iteration.status());
            return;
        }
        const auto* item_pin = data_pin(node, "item", true);
        const auto* index_pin = data_pin(node, "index", true);
        if (item_pin == nullptr || index_pin == nullptr) {
            fail(&node, runtime_error(&node, "Flow.ForEach item/index outputs are missing"));
            return;
        }
        ActivationContext transaction(context_, iteration.value(), next_activation_id(node),
                                      runtime_node_id(node.node_id));
        const auto item = state_it->second.items[state_it->second.index].dump();
        const auto index = std::to_string(state_it->second.index);
        transaction.put_data(item_pin->pin_id, item_pin->schema_id, item_pin->type_id,
                             {item.begin(), item.end()});
        transaction.put_data(index_pin->pin_id, index_pin->schema_id, index_pin->type_id,
                             {index.begin(), index.end()});
        const auto committed = transaction.commit();
        if (!committed.ok()) {
            fail(&node, committed);
            return;
        }
        enqueue_successors(node, iteration.value(), std::nullopt, node.control.body_entry_pin_id);
        mark_succeeded(node);
    }

    void activate_while_iteration(const compiler::PlanNode& node,
                                  std::map<LoopAddress, LoopState>::iterator state_it) {
        const auto iteration = state_it->second.parent.child(
            ContextSegmentKind::kLoopIteration,
            context_component_identity("iteration", {runtime_node_id(node.node_id),
                                                     std::to_string(state_it->second.index)}));
        if (!iteration.ok()) {
            fail(&node, iteration.status());
            return;
        }
        const auto dependencies = evaluate_pure_dependencies(node, iteration.value(), true);
        if (!dependencies.ok()) {
            fail(&node, dependencies);
            return;
        }
        if (call_request_) return;
        const auto materialized =
            materialize_inputs(node, iteration.value(), next_activation_id(node) + ":inputs");
        if (!materialized.ok()) {
            fail(&node, materialized);
            return;
        }
        const auto* condition_pin = data_pin(node, node.control.condition_pin_id, false);
        if (condition_pin == nullptr) {
            fail(&node, runtime_error(&node, "Flow.While condition pin is missing"));
            return;
        }
        const auto payload = resolve_data(context_, iteration.value(),
                                          runtime_node_id(node.node_id), *condition_pin);
        if (!payload.has_value()) {
            fail(&node, runtime_error(&node, "Flow.While condition was not materialized"));
            return;
        }
        const auto condition = parse_boolean(*payload);
        if (!condition.ok()) {
            fail(&node, condition.status());
            return;
        }
        if (!condition.value()) {
            const auto parent = state_it->second.parent;
            loop_states_.erase(state_it);
            enqueue_successors(node, parent, std::nullopt, "completed");
            mark_succeeded(node);
            return;
        }
        if (state_it->second.index >= node.control.max_iterations) {
            loop_states_.erase(state_it);
            fail(&node, runtime_error(&node, "Flow.While max_iterations was exceeded"));
            return;
        }
        enqueue_successors(node, iteration.value(), std::nullopt, node.control.body_entry_pin_id);
        mark_succeeded(node);
    }

    void enqueue_successors(const compiler::PlanNode& node, const ContextAddress& context,
                            std::optional<std::string_view> excluded_pin = std::nullopt,
                            std::optional<std::string_view> selected_pin = std::nullopt) {
        auto successors = successors_for(plan_, node.node_id, selected_pin);
        for (const auto* successor : successors) {
            if (excluded_pin.has_value()) {
                const auto pin = std::find_if(
                    node.outputs.begin(), node.outputs.end(),
                    [&](const auto& output) { return output.pin_id == successor->source_pin_id; });
                if (*excluded_pin == "failed") {
                    if (pin != node.outputs.end() &&
                        (pin->exec.outcome_class == blueprint::ExecOutcomeClass::kFailure ||
                         pin->exec.outcome_class == blueprint::ExecOutcomeClass::kCancellation))
                        continue;
                    if ((pin == node.outputs.end() || pin->exec.empty()) &&
                        successor->source_pin_id == "failed")
                        continue;
                } else if (successor->source_pin_id == *excluded_pin)
                    continue;
            }
            ExecutionToken token;
            token.activation_id = context_component_identity(
                "activation", {context_.run_id(), std::to_string(next_activation_sequence_++),
                               runtime_node_id(successor->target_node_id)});
            token.context = context;
            token.source_node_id = runtime_node_id(successor->source_node_id);
            token.source_exec_pin = successor->source_pin_id;
            token.target_node_id = runtime_node_id(successor->target_node_id);
            token.target_exec_pin = successor->target_pin_id;
            if (current_token_.has_value() &&
                node.control.kind != blueprint::ControlNodeKind::kParallelFork &&
                node.control.kind != blueprint::ControlNodeKind::kParallelJoin) {
                token.parallel_group_id = current_token_->parallel_group_id;
                token.parallel_branch_id = current_token_->parallel_branch_id;
            }
            token.sequence = next_sequence_++;
            queue_.push(std::move(token));
        }
    }

    std::string next_activation_id(const compiler::PlanNode& node) {
        return context_component_identity(
            "activation", {context_.run_id(), std::to_string(next_activation_sequence_++),
                           runtime_node_id(node.node_id)});
    }

    void fail(const compiler::PlanNode* node, const Status& status) {
        fatal_error_ = true;
        if (node == nullptr) node = find_node(plan_, plan_.control_flow.entry_node_id);
        if (node != nullptr) {
            const auto runtime_id = runtime_node_id(node->node_id);
            succeeded_nodes_.erase(runtime_id);
            resumed_nodes_.erase(runtime_id);
            failed_nodes_.insert(runtime_id);
            emit_node_event(ExecutionEvent::Type::kTaskFailed, *node, status.message());
            const auto projected = project_node(*node);
            emit_failure(context_, &projected, status);
            return;
        }
        emit_failure(context_, nullptr, status);
    }

    void mark_succeeded(const compiler::PlanNode& node) {
        const auto runtime_id = runtime_node_id(node.node_id);
        if (failed_nodes_.find(runtime_id) != failed_nodes_.end()) return;
        cache_hit_nodes_.erase(runtime_id);
        if (resumed_nodes_.find(runtime_id) == resumed_nodes_.end()) {
            succeeded_nodes_.insert(runtime_id);
        }
        emit_node_event(ExecutionEvent::Type::kTaskCompleted, node);
    }

    void mark_cache_hit(const compiler::PlanNode& node) {
        const auto runtime_id = runtime_node_id(node.node_id);
        if (failed_nodes_.find(runtime_id) != failed_nodes_.end()) return;
        succeeded_nodes_.erase(runtime_id);
        if (resumed_nodes_.find(runtime_id) == resumed_nodes_.end()) {
            cache_hit_nodes_.insert(runtime_id);
        }
        const auto key = context_.cache_key_for_node(runtime_id);
        emit_node_event(ExecutionEvent::Type::kTaskSkippedByCache, node,
                        key.has_value() ? key->to_string() : std::string{});
    }

    void finalize_node_states() {
        result_.total_tasks = plan_.nodes.size();
        result_.succeeded = succeeded_nodes_.size();
        result_.failed = failed_nodes_.size();
        result_.handled_failures = handled_failed_nodes_.size();
        result_.skipped_by_cache = cache_hit_nodes_.size();
        result_.skipped_by_resume = resumed_nodes_.size();
        result_.skipped_by_control = 0;
        result_.cancelled = 0;
        result_.paused = 0;
        for (const auto& node : plan_.nodes) {
            const auto runtime_id = runtime_node_id(node.node_id);
            if (succeeded_nodes_.find(runtime_id) != succeeded_nodes_.end() ||
                cache_hit_nodes_.find(runtime_id) != cache_hit_nodes_.end() ||
                resumed_nodes_.find(runtime_id) != resumed_nodes_.end() ||
                failed_nodes_.find(runtime_id) != failed_nodes_.end() ||
                handled_failed_nodes_.find(runtime_id) != handled_failed_nodes_.end()) {
                continue;
            }
            if (paused_run_) {
                ++result_.paused;
            } else if (cancelled_run_) {
                ++result_.cancelled;
                emit_node_event(ExecutionEvent::Type::kTaskCancelled, node,
                                "run cancellation left this node pending");
            } else {
                ++result_.skipped_by_control;
                emit_node_event(ExecutionEvent::Type::kTaskSkippedByControl, node,
                                "control path was not selected");
            }
        }
        if (paused_run_ && result_.paused == 0) result_.paused = 1;
        result_.completed_with_recovery =
            result_.failed == 0 && result_.cancelled == 0 && result_.paused == 0 &&
            (result_.handled_failures > 0 || nested_recovery_) &&
            result_.succeeded + result_.handled_failures + result_.skipped_by_cache +
                    result_.skipped_by_resume + result_.skipped_by_control ==
                result_.total_tasks;
        result_.all_succeeded = result_.failed == 0 && result_.cancelled == 0 &&
                                result_.paused == 0 && result_.handled_failures == 0 &&
                                !nested_recovery_ &&
                                result_.succeeded + result_.skipped_by_cache +
                                        result_.skipped_by_resume + result_.skipped_by_control ==
                                    result_.total_tasks;
    }

    void emit_outcome_event(const compiler::PlanNode& node,
                            const compiler::CompiledOutcomeRoute* route, bool handled,
                            std::string_view fallback_outcome = "failed") {
        ExecutionEvent event;
        event.type = ExecutionEvent::Type::kControlOutcomeRouted;
        event.run_id = context_.run_id();
        event.graph_id = plan_.graph_id;
        event.plan_id = plan_.id;
        event.node_id = runtime_node_id(node.node_id);
        event.manifest_node_id = node.manifest_node_id;
        event.plugin_id = node.plugin_id;
        event.node_name = node.manifest_node_id;
        event.outcome_id = route == nullptr ? std::string(fallback_outcome) : route->outcome_id;
        event.outcome_class =
            route == nullptr ? "failure" : std::string(blueprint::to_string(route->outcome_class));
        event.route_kind = route == nullptr ? (handled ? "explicit_successor" : "graph_failed")
                                            : std::string(compiler::to_string(route->route_kind));
        if (route != nullptr) {
            event.target_node_id = runtime_node_id(route->target_node_id);
            event.target_pin_id = route->target_pin_id;
        }
        event.failure_handled = handled;
        event.message = handled ? "failure outcome routed to explicit recovery successor"
                                : "unhandled failure outcome routed to Graph Failed";
        event.timestamp = std::chrono::system_clock::now();
        context_.emit_event(event);
    }

    void emit_graph_terminal_event(const compiler::PlanNode& node, std::string message) {
        ExecutionEvent event;
        event.type = ExecutionEvent::Type::kGraphTerminalEntered;
        event.run_id = context_.run_id();
        event.graph_id = plan_.graph_id;
        event.plan_id = plan_.id;
        event.node_id = runtime_node_id(node.node_id);
        event.manifest_node_id = node.manifest_node_id;
        event.plugin_id = node.plugin_id;
        event.node_name = node.manifest_node_id;
        event.outcome_id = "failed";
        event.outcome_class = "failure";
        event.route_kind = "graph_failed";
        event.message = std::move(message);
        event.timestamp = std::chrono::system_clock::now();
        context_.emit_event(event);
    }

    void emit_node_event(ExecutionEvent::Type type, const compiler::PlanNode& node,
                         std::string message = {}) {
        ExecutionEvent event;
        event.type = type;
        event.run_id = context_.run_id();
        event.graph_id = plan_.graph_id;
        event.plan_id = plan_.id;
        event.node_id = runtime_node_id(node.node_id);
        event.manifest_node_id = node.manifest_node_id;
        event.plugin_id = node.plugin_id;
        event.adapter_id = node.adapter_id;
        event.dataset_mapping_id = node.dataset_mapping_id;
        event.node_name = node.manifest_node_id;
        event.message = std::move(message);
        event.timestamp = std::chrono::system_clock::now();
        context_.emit_event(event);
    }

    void emit_run_event(ExecutionEvent::Type type, std::string message = {}) {
        if (!run_events_) return;
        ExecutionEvent event;
        event.type = type;
        event.run_id = context_.run_id();
        event.graph_id = plan_.graph_id;
        event.plan_id = plan_.id;
        event.message = std::move(message);
        event.timestamp = std::chrono::system_clock::now();
        context_.emit_event(event);
    }

    const compiler::ExecutionPlan& plan_;
    RunContext& context_;
    NodeActivationEngine activation_engine_;
    const HybridExecutionCheckpoint* initial_checkpoint_ = nullptr;
    const HybridCallCompletion* completion_ = nullptr;
    bool yield_calls_ = false;
    bool run_events_ = true;
    const HybridPlanProjection* projection_ = nullptr;
    std::optional<ExecutionToken> pending_call_;
    std::optional<ExecutionToken> current_token_;
    std::optional<HybridCallRequest> call_request_;
    std::string restored_language_checkpoint_;
    std::priority_queue<ExecutionToken, std::vector<ExecutionToken>, TokenLater> queue_;
    std::map<LoopAddress, LoopState> loop_states_;
    std::map<LoopAddress, LoopState> activation_loop_snapshot_;
    using ParallelJoinAddress = std::pair<std::string, ContextAddress>;
    std::map<ParallelJoinAddress, std::set<std::string>> parallel_join_states_;
    ExecutionResult result_;
    std::uint64_t next_sequence_ = 0;
    std::uint64_t next_activation_sequence_ = 0;
    std::uint64_t processed_tokens_ = 0;
    std::set<std::string> succeeded_nodes_;
    std::set<std::string> cache_hit_nodes_;
    std::set<std::string> resumed_nodes_;
    std::set<std::string> failed_nodes_;
    std::set<std::string> handled_failed_nodes_;
    std::optional<HybridExecutionCheckpoint> checkpoint_;
    bool cancelled_run_ = false;
    bool paused_run_ = false;
    bool nested_recovery_ = false;
    bool fatal_error_ = false;
};

}  // namespace

HybridExecutionStep HybridTokenExecutor::step(const compiler::ExecutionPlan& plan,
                                              RunContext& context,
                                              const HybridExecutionCheckpoint* checkpoint,
                                              const HybridCallCompletion* completion,
                                              bool nested_frame,
                                              const HybridPlanProjection* projection) const {
    HybridRuntime runtime(plan, context, node_executors_, adapter_executors_, language_runtime_,
                          checkpoint, completion, true, !nested_frame, projection);
    HybridExecutionStep result;
    result.execution = runtime.run();
    result.checkpoint = runtime.checkpoint();
    result.call = runtime.call_request();
    return result;
}

ExecutionResult HybridTokenExecutor::execute(const compiler::ExecutionPlan& plan,
                                             RunContext& context) const {
    HybridSnapshotSession snapshot_session(context, plan);
    if (language_runtime_ == nullptr) {
        HybridRuntime runtime(plan, context, node_executors_, adapter_executors_, nullptr);
        auto result = runtime.run();
        snapshot_session.write(result, runtime.checkpoint());
        return result;
    }
    std::optional<HybridExecutionCheckpoint> checkpoint;
    std::optional<HybridCallCompletion> completion;
    for (;;) {
        auto current = step(plan, context, checkpoint ? &*checkpoint : nullptr,
                            completion ? &*completion : nullptr);
        completion.reset();
        if (!current.call) {
            snapshot_session.write(current.execution, current.checkpoint);
            return current.execution;
        }
        checkpoint = std::move(current.checkpoint);
        if (!checkpoint) {
            ExecutionResult failed;
            failed.failed = 1;
            snapshot_session.write(failed, std::nullopt);
            return failed;
        }
        const auto child_started = std::chrono::steady_clock::now();
        auto invoked =
            !checkpoint->language_checkpoint_json.empty()
                ? language_runtime_->resume(checkpoint->language_checkpoint_json, context)
                : language_runtime_->invoke(
                      current.call->target_asset_id,
                      plan.language.root_asset_id + "/" + current.call->node_id,
                      std::move(current.call->inputs), context);
        const auto child_elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
                                       std::chrono::steady_clock::now() - child_started)
                                       .count();
        for (auto& loop : checkpoint->loops)
            loop.elapsed_ms += static_cast<std::uint64_t>(child_elapsed);
        if (invoked.ok() && invoked.value().paused) {
            checkpoint->language_checkpoint_json = std::move(invoked.value().checkpoint_json);
            ExecutionResult paused;
            paused.total_tasks = plan.nodes.size();
            paused.paused = 1;
            context.mark_paused(context.run_id() + ".hybrid.language.pause");
            snapshot_session.write(paused, checkpoint);
            return paused;
        }
        completion = HybridCallCompletion{};
        if (!invoked.ok())
            completion->status = invoked.status();
        else {
            completion->outputs = std::move(invoked.value().outputs);
            completion->frame_id = std::move(invoked.value().frame_id);
            completion->completed_with_recovery = invoked.value().completed_with_recovery;
        }
        checkpoint->language_checkpoint_json.clear();
    }
}

}  // namespace openocean::runtime
