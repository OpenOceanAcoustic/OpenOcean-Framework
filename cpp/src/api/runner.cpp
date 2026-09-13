#include "openocean/identity/execution_identity.hpp"
#include "openocean/api/runner.hpp"
#include "openocean/runtime/blueprint_language_runtime.hpp"
#include "openocean/runtime/hybrid_token_executor.hpp"
#include "openocean/runtime/hybrid_checkpoint.hpp"

#include "openocean/cache/cache_store.hpp"
#include "openocean/cache/fingerprint.hpp"
#include "openocean/compiler/execution_plan_validator.hpp"
#include "openocean/diagnostics/severity.hpp"
#include "openocean/provenance/provenance_writer.hpp"
#include "openocean/provenance/run_snapshot_comparator.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <set>
#include <filesystem>
#include <memory>
#include <system_error>
#include <stdexcept>
#include <utility>

namespace openocean {
namespace api {

namespace {

[[nodiscard]] bool graph_supplied(const blueprint::Graph& graph) noexcept {
    return !graph.id.empty() || !graph.nodes.empty() || !graph.edges.empty();
}

[[nodiscard]] compiler::CompileResult compile_request(
    const compiler::GraphCompiler& compiler,
    const RunnerRequest& request) {
    if (request.blueprint_document.has_value()) {
        return compiler.compile(*request.blueprint_document, request.compile_options);
    }
    return compiler.compile(request.graph, request.compile_options);
}

[[nodiscard]] bool is_error(const diagnostics::Diagnostic& diagnostic) noexcept {
    return diagnostic.severity == diagnostics::Severity::kError ||
           diagnostic.severity == diagnostics::Severity::kFatal;
}

[[nodiscard]] diagnostics::Diagnostic runner_error(std::string code,
                                                   std::string message,
                                                   std::string field_path,
                                                   std::string suggestion) {
    auto diagnostic = diagnostics::Diagnostic::error(std::move(code), std::move(message));
    diagnostic.field_path = std::move(field_path);
    diagnostic.suggestion = std::move(suggestion);
    return diagnostic;
}

void append_diagnostics(std::vector<diagnostics::Diagnostic>& target,
                        std::vector<diagnostics::Diagnostic> source) {
    target.insert(target.end(),
                  std::make_move_iterator(source.begin()),
                  std::make_move_iterator(source.end()));
}

[[nodiscard]] Status seed_blueprint_node_payloads(
    const RunnerRequest& request,
    const compiler::ExecutionPlan& plan,
    runtime::RunContext& context) {
    if (!request.blueprint_document.has_value()) return Status::Ok();
    for (const auto& node : plan.nodes) {
        const auto payload = request.blueprint_document->node_payloads.find(node.node_id);
        if (payload == request.blueprint_document->node_payloads.end()) continue;
        std::string text;
        try {
            text = payload->second.dump();
        } catch (const nlohmann::json::exception&) {
            return Status::Error(
                ErrorCode::kJsonSyntax,
                "Blueprint fixed node payload cannot be serialized",
                "runner.blueprint_payload", node.node_id, {}, {},
                "Store a finite canonical JSON payload in BlueprintDocument.");
        }
        runtime::RunContext::DataPayload bytes(text.begin(), text.end());
        std::size_t seeded = 0;
        for (const auto& pin : node.inputs) {
            if (pin.kind != blueprint::PinKind::kData) continue;
            context.put_data(runtime::ContextAddress::root(), node.node_id,
                             pin.pin_id, pin.schema_id, pin.type_id, bytes);
            ++seeded;
        }
        if (seeded != 0U) {
            context.merge_node_provenance_attributes(node.node_id, {
                {"blueprint.fixed_input.seeded", "true"},
                {"blueprint.fixed_input.pin_count", std::to_string(seeded)},
            });
        }
    }
    return Status::Ok();
}

[[nodiscard]] Status seed_hybrid_control_payloads(
    const RunnerRequest& request,
    const compiler::ExecutionPlan& plan,
    runtime::RunContext& context) {
    if (!request.blueprint_document.has_value()) return Status::Ok();

    for (const auto& node : plan.nodes) {
        std::string pin_id;
        switch (node.control.kind) {
            case blueprint::ControlNodeKind::kIf:
            case blueprint::ControlNodeKind::kWhile:
                pin_id = node.control.condition_pin_id;
                break;
            case blueprint::ControlNodeKind::kForEach:
                pin_id = node.control.parameter_pin_id;
                break;
            default:
                continue;
        }
        if (pin_id.empty()) continue;

        const auto payload = request.blueprint_document->node_payloads.find(node.node_id);
        if (payload == request.blueprint_document->node_payloads.end()) continue;
        if (!payload->second.is_object()) {
            return Status::Error(
                ErrorCode::kTypeMismatch,
                "Framework control node payload must be a JSON object",
                "runner.hybrid_control_payload", node.node_id, pin_id, {},
                "Store the fixed control value in the node's declared value field.");
        }
        const auto value = payload->second.find("value");
        if (value == payload->second.end()) continue;

        const auto pin = std::find_if(
            node.inputs.begin(), node.inputs.end(), [&](const auto& candidate) {
                return candidate.kind == blueprint::PinKind::kData &&
                       candidate.pin_id == pin_id;
            });
        if (pin == node.inputs.end()) {
            return Status::Error(
                ErrorCode::kSchemaViolation,
                "Framework control node fixed value targets a missing data pin",
                "runner.hybrid_control_payload", node.node_id, pin_id, {},
                "Recompile the Blueprint with a valid Framework flow-node contract.");
        }
        std::string text;
        try {
            text = value->dump();
        } catch (const nlohmann::json::exception&) {
            return Status::Error(ErrorCode::kJsonSyntax,
                "Framework control value cannot be serialized as canonical JSON",
                "runner.hybrid_control_payload", node.node_id, pin_id, {},
                "Use a valid UTF-8 JSON value for this control input.");
        }
        context.put_data(runtime::ContextAddress::root(), node.node_id, pin->pin_id,
                         pin->schema_id, pin->type_id,
                         runtime::RunContext::DataPayload(text.begin(), text.end()));
        context.set_node_provenance_attribute(
            node.node_id, "control.fixed_input.pin_id", pin->pin_id);
    }
    return Status::Ok();
}

[[nodiscard]] std::vector<diagnostics::Diagnostic> validate_snapshot_consistency(
    const RunnerRequest& request,
    const compiler::ExecutionPlan& plan,
    const runtime::ExecutionResult& execution) {
    std::vector<diagnostics::Diagnostic> diagnostics;
    if (request.snapshot_path.empty()) return diagnostics;

    provenance::ProvenanceWriter writer;
    auto read = writer.read_json(request.snapshot_path);
    if (read.is_error()) {
        const auto status = read.status();
        diagnostics.push_back(runner_error("OO-RUNNER-SNAPSHOT-001",
                                           status.message(),
                                           "snapshot_path",
                                           "Write and read back a valid RunSnapshot before reporting success."));
        return diagnostics;
    }
    diagnostics = provenance::validate_run_snapshot_consistency(plan,
                                                                execution,
                                                                std::move(read).value());
    return diagnostics;
}

[[nodiscard]] bool has_plan_node(const compiler::ExecutionPlan& plan,
                                 const std::string& node_id) {
    return std::any_of(plan.nodes.begin(), plan.nodes.end(), [&](const auto& node) {
        return node.node_id == node_id;
    });
}

[[nodiscard]] std::vector<diagnostics::Diagnostic> build_resume_checkpoint(
    const RunnerRequest& request,
    const compiler::ExecutionPlan& plan,
    runtime::ResumeCheckpoint& checkpoint) {
    std::vector<diagnostics::Diagnostic> diagnostics;
    if (request.resume_snapshot_path.empty()) return diagnostics;

    provenance::ProvenanceWriter writer;
    auto read = writer.read_json(request.resume_snapshot_path);
    if (read.is_error()) {
        const auto status = read.status();
        diagnostics.push_back(runner_error("OO-RUNNER-RESUME-001",
                                           status.message(),
                                           "resume_snapshot_path",
                                           "Pass a readable paused RunSnapshot produced by OpenOcean."));
        return diagnostics;
    }

    const auto snapshot = std::move(read).value();
    if (snapshot.metadata.outcome != provenance::RunOutcome::kPaused) {
        diagnostics.push_back(runner_error("OO-RUNNER-RESUME-002",
                                           "Resume requires a paused RunSnapshot",
                                           "resume_snapshot_path",
                                           "Use a snapshot whose metadata.outcome is paused."));
        return diagnostics;
    }
    if (auto it = snapshot.attributes.find("checkpoint.resumable");
        it != snapshot.attributes.end() && it->second != "true") {
        diagnostics.push_back(runner_error("OO-RUNNER-RESUME-002",
                                           "Resume snapshot is not marked resumable",
                                           "resume_snapshot_path.attributes.checkpoint.resumable",
                                           "Use a paused snapshot with checkpoint.resumable=true."));
        return diagnostics;
    }
    if (!snapshot.metadata.graph_id.empty() && snapshot.metadata.graph_id != plan.graph_id) {
        diagnostics.push_back(runner_error("OO-RUNNER-RESUME-003",
                                           "Resume snapshot graph_id does not match compiled plan",
                                           "resume_snapshot_path.metadata.graph_id",
                                           "Resume with the same graph that produced the paused snapshot."));
        return diagnostics;
    }
    if (!snapshot.metadata.plan_id.empty() && snapshot.metadata.plan_id != plan.id) {
        diagnostics.push_back(runner_error("OO-RUNNER-RESUME-004",
                                           "Resume snapshot plan_id does not match compiled plan",
                                           "resume_snapshot_path.metadata.plan_id",
                                           "Resume after compiling the same graph and options."));
        return diagnostics;
    }
    if (!plan.blueprint_digest.empty()) {
        const auto digest_key = plan.blueprint_authoring_digest.empty()
            ? "blueprint.content_digest"
            : "blueprint.execution_digest";
        const auto blueprint = snapshot.attributes.find(digest_key);
        if (blueprint == snapshot.attributes.end() || blueprint->second != plan.blueprint_digest) {
            diagnostics.push_back(runner_error(
                "OO-RUNNER-RESUME-007",
                "Resume snapshot Blueprint digest does not match the compiled document",
                std::string("resume_snapshot_path.attributes.") + digest_key,
                "Resume with the same executable Blueprint semantics."));
            return diagnostics;
        }
        const auto expected_plan_digest = cache::fingerprint_execution_plan(plan);
        const auto snapshot_plan_digest = snapshot.attributes.find("plan_digest");
        if (expected_plan_digest.ok() &&
            (snapshot_plan_digest == snapshot.attributes.end() ||
             snapshot_plan_digest->second != expected_plan_digest.value().to_hex())) {
            diagnostics.push_back(runner_error(
                "OO-RUNNER-RESUME-008",
                "Resume snapshot plan digest does not match the compiled plan",
                "resume_snapshot_path.attributes.plan_digest",
                "Resume with identical node configuration, contracts and plugin versions."));
            return diagnostics;
        }
    }

    const auto locked_plan = cache::fingerprint_execution_plan(plan);
    const auto saved_plan = snapshot.attributes.find("plan_digest");
    if (!locked_plan.ok() || saved_plan == snapshot.attributes.end() ||
        saved_plan->second != locked_plan.value().to_hex()) {
        diagnostics.push_back(runner_error("OO-RUNNER-RESUME-008",
            "Resume snapshot execution identity does not match the prepared plan",
            "resume_snapshot_path.attributes.plan_digest",
            "Use the exact original plan and locked dependencies; old identities cannot resume."));
    }
    const auto language = snapshot.attributes.find("checkpoint.language.json");
    if (language != snapshot.attributes.end()) {
        try {
            if (language->second.size() > std::size_t{64} * 1024U * 1024U) {
                throw std::runtime_error("nested checkpoint exceeds the 64 MiB transport budget");
            }
            const auto saved = nlohmann::json::parse(language->second);
            if (!saved.is_object() || saved.size() > plan.nodes.size()) {
                throw std::runtime_error("nested checkpoint map is invalid");
            }
            for (const auto& [node_id, encoded] : saved.items()) {
                if (!encoded.is_string()) throw std::runtime_error("nested checkpoint must be encoded JSON");
                const auto node = std::find_if(plan.nodes.begin(), plan.nodes.end(),
                    [&](const auto& candidate) { return candidate.node_id == node_id; });
                const auto text = encoded.get<std::string>();
                const auto call = runtime::parse_language_checkpoint(text);
                if (node == plan.nodes.end() || !call.ok() || call.value().frames.empty() ||
                    call.value().source_run_id != snapshot.metadata.run_id ||
                    call.value().program_digest != plan.language.digest ||
                    call.value().frames.front().asset_id != node->language.target_asset_id ||
                    call.value().frames.front().call_site_path != plan.language.root_asset_id + "/" + node_id) {
                    throw std::runtime_error("nested checkpoint identity or call-site binding is invalid");
                }
                const auto record = std::find_if(snapshot.nodes.begin(), snapshot.nodes.end(),
                    [&](const auto& item) { return item.node_id == node_id; });
                if (record != snapshot.nodes.end() && (record->completed || record->skipped_by_cache || record->skipped_by_resume)) {
                    throw std::runtime_error("completed node cannot also have a pending nested call");
                }
                checkpoint.language_checkpoints.emplace(node_id, text);
            }
        } catch (const std::exception& error) {
            diagnostics.push_back(runner_error("OO-RUNNER-RESUME-LANGUAGE-001", error.what(),
                "resume_snapshot_path.attributes.checkpoint.language.json",
                "Restore the original paused snapshot and its exact locked call structure."));
            return diagnostics;
        }
    }

    checkpoint.checkpoint_id = snapshot.attributes.count("checkpoint.id") == 0
        ? snapshot.metadata.run_id + ".resume"
        : snapshot.attributes.at("checkpoint.id");
    checkpoint.source_run_id = snapshot.metadata.run_id;
    checkpoint.source_snapshot_path = request.resume_snapshot_path.string();

    const bool hybrid_resume =
        plan.execution_model == blueprint::GraphExecutionModel::kHybridToken;
    if (hybrid_resume) {
        const auto path_fact = snapshot.attributes.find("checkpoint.hybrid.path");
        const auto digest_fact = snapshot.attributes.find("checkpoint.hybrid.digest");
        if (path_fact == snapshot.attributes.end() || digest_fact == snapshot.attributes.end()) {
            diagnostics.push_back(runner_error(
                "OO-RUNNER-RESUME-HYBRID-001",
                "Paused hybrid snapshot is missing checkpoint path or digest facts",
                "resume_snapshot_path.attributes.checkpoint.hybrid",
                "Resume from a snapshot produced by HybridTokenExecutor v1."));
            return diagnostics;
        }
        const std::filesystem::path relative(path_fact->second);
        if (relative.empty() || relative.is_absolute() || relative.has_parent_path() ||
            relative.filename() != relative) {
            diagnostics.push_back(runner_error(
                "OO-RUNNER-RESUME-HYBRID-002",
                "Hybrid checkpoint path must be a file beside the RunSnapshot",
                "resume_snapshot_path.attributes.checkpoint.hybrid.path",
                "Do not edit checkpoint paths or move a sidecar independently."));
            return diagnostics;
        }
        auto hybrid = runtime::read_hybrid_checkpoint(
            request.resume_snapshot_path.parent_path() / relative);
        if (!hybrid.ok()) {
            diagnostics.push_back(runner_error(
                "OO-RUNNER-RESUME-HYBRID-003", hybrid.status().message(),
                "resume_snapshot_path.attributes.checkpoint.hybrid.path",
                "Restore the original checkpoint sidecar or restart the run."));
            return diagnostics;
        }
        const auto expected_plan_digest = cache::fingerprint_execution_plan(plan);
        const auto& value = hybrid.value();
        if (value.payload_digest != digest_fact->second ||
            value.context_schema_version != plan.context_schema_version ||
            value.plan_id != plan.id || !expected_plan_digest.ok() ||
            value.plan_digest != expected_plan_digest.value().to_hex() ||
            value.blueprint_digest != plan.blueprint_digest ||
            value.version_lock_digest != runtime::hybrid_version_lock_digest(plan)) {
            diagnostics.push_back(runner_error(
                "OO-RUNNER-RESUME-HYBRID-004",
                "Hybrid checkpoint does not match Snapshot, Plan, Blueprint, version lock, or context schema",
                "resume_snapshot_path.attributes.checkpoint.hybrid.digest",
                "Resume only with the exact executable Blueprint and installed plugin versions."));
            return diagnostics;
        }
        auto serialized = runtime::serialize_hybrid_checkpoint(value);
        if (!serialized.ok()) {
            diagnostics.push_back(runner_error(
                "OO-RUNNER-RESUME-HYBRID-005", serialized.status().message(),
                "resume_snapshot_path.attributes.checkpoint.hybrid",
                "Regenerate the paused checkpoint with a supported Runtime."));
            return diagnostics;
        }
        checkpoint.hybrid_checkpoint_json = std::move(serialized).value();
        checkpoint.hybrid_checkpoint_digest = value.payload_digest;
    }

    nlohmann::json nested_records = nlohmann::json::array();
    std::size_t nested_record_bytes = 1;
    std::set<std::string> nested_record_ids;
    for (const auto& node : snapshot.nodes) {
        if (node.node_id.empty()) continue;
        if (!has_plan_node(plan, node.node_id)) {
            if (provenance::matches_nested_snapshot_source(plan, node) &&
                nested_record_ids.insert(node.node_id).second) {
                const nlohmann::json encoded = node;
                nested_record_bytes += encoded.dump().size() + 1U;
                if (nested_records.size() >= 65536U || nested_record_bytes > std::size_t{16} * 1024U * 1024U) {
                    diagnostics.push_back(runner_error("OO-RUNNER-RESUME-PROVENANCE-001",
                        "Nested snapshot provenance exceeds 65536 records or 16 MiB",
                        "resume_snapshot_path.nodes",
                        "Use a bounded paused run; provenance cannot be silently truncated."));
                    return diagnostics;
                }
                nested_records.push_back(encoded);
                continue; // Observations never become outer completed_nodes.
            }
            diagnostics.push_back(runner_error("OO-RUNNER-RESUME-005",
                                               "Resume snapshot node does not match the locked plan or callable source",
                                               "resume_snapshot_path.nodes[].node_id",
                                               "Resume with the same graph revision or discard the stale checkpoint."));
            continue;
        }
        if (node.completed || node.skipped_by_cache || node.skipped_by_resume ||
            node.skipped_by_control) {
            checkpoint.completed_nodes.push_back(node.node_id);
        }
    }
    if (!nested_records.empty()) checkpoint.nested_snapshot_records_json = nested_records.dump();

    for (const auto& node : plan.nodes) {
        const auto completed = std::find(checkpoint.completed_nodes.begin(),
                                         checkpoint.completed_nodes.end(),
                                         node.node_id);
        if (completed == checkpoint.completed_nodes.end()) {
            checkpoint.pending_nodes.push_back(node.node_id);
        }
    }

    if (checkpoint.completed_nodes.empty() && !hybrid_resume && checkpoint.language_checkpoints.empty()) {
        diagnostics.push_back(runner_error("OO-RUNNER-RESUME-006",
                                           "Resume snapshot has no completed nodes to skip",
                                           "resume_snapshot_path.nodes",
                                           "Run normally or resume from a checkpoint with completed node facts."));
    }
    return diagnostics;
}

[[nodiscard]] std::vector<diagnostics::Diagnostic> validate_run_request(
    const RunnerRequest& request) {
    std::vector<diagnostics::Diagnostic> diagnostics;
    if (request.run_id.empty()) {
        diagnostics.push_back(runner_error("OO-RUNNER-REQUEST-001",
                                           "RunnerRequest requires run_id",
                                           "run_id",
                                           "Provide a stable run id for Runtime events and RunSnapshot."));
    }
    if (request.workflow_name.empty()) {
        diagnostics.push_back(runner_error("OO-RUNNER-REQUEST-002",
                                           "RunnerRequest requires workflow_name",
                                           "workflow_name",
                                           "Provide a workflow name for Runtime events and RunSnapshot."));
    }
    if (request.node_executors == nullptr) {
        diagnostics.push_back(runner_error("OO-RUNNER-REQUEST-003",
                                           "RunnerRequest requires node executor registry",
                                           "node_executors",
                                           "Install a NodeExecutorRegistry before running a graph."));
    }
    if (request.blueprint_document.has_value() && graph_supplied(request.graph)) {
        diagnostics.push_back(runner_error(
            "OO-RUNNER-REQUEST-005",
            "RunnerRequest cannot contain both BlueprintDocument and legacy Graph",
            "blueprint_document",
            "Use BlueprintDocument as the canonical request or Graph as the compatibility input."));
    }
    if (!request.cache_root.empty()) {
        std::error_code ec;
        const auto exists = std::filesystem::exists(request.cache_root, ec);
        if (ec) {
            diagnostics.push_back(runner_error("OO-RUNNER-REQUEST-004",
                                               "RunnerRequest cache_root cannot be inspected",
                                               "cache_root",
                                               "Choose a readable cache root path."));
        } else if (exists && !std::filesystem::is_directory(request.cache_root, ec)) {
            diagnostics.push_back(runner_error("OO-RUNNER-REQUEST-004",
                                               "RunnerRequest cache_root must be a directory",
                                               "cache_root",
                                               "Use a directory for Runtime cache storage."));
        }
    }
    if (request.trace_config.has_value() && request.trace_config->enabled &&
        request.trace_config->output_path.empty()) {
        diagnostics.push_back(runner_error(
            "OO-RUNNER-REQUEST-TRACE-001",
            "Enabled trace requires an output path",
            "trace_config.output_path",
            "Choose a concrete .ootrace output path before starting Runtime."));
    }
    return diagnostics;
}

}  // namespace

std::string_view to_string(RunnerStage stage) noexcept {
    switch (stage) {
        case RunnerStage::kNone: return "none";
        case RunnerStage::kRequestValidation: return "request_validation";
        case RunnerStage::kCompile: return "compile";
        case RunnerStage::kRuntime: return "runtime";
        case RunnerStage::kTrace: return "trace";
        case RunnerStage::kSnapshot: return "snapshot";
        case RunnerStage::kComplete: return "complete";
    }
    return "none";
}

std::string_view to_string(RunnerStatus status) noexcept {
    switch (status) {
        case RunnerStatus::kUnknown: return "unknown";
        case RunnerStatus::kSucceeded: return "succeeded";
        case RunnerStatus::kInvalidRequest: return "invalid_request";
        case RunnerStatus::kCompileFailed: return "compile_failed";
        case RunnerStatus::kRuntimeFailed: return "runtime_failed";
        case RunnerStatus::kTraceFailed: return "trace_failed";
        case RunnerStatus::kSnapshotFailed: return "snapshot_failed";
    }
    return "unknown";
}

Runner::Runner(types::TypeRegistry registry)
    : compiler_(std::move(registry)) {}

const types::TypeRegistry& Runner::type_registry() const noexcept {
    return compiler_.type_registry();
}

void Runner::set_type_registry(types::TypeRegistry registry) {
    compiler_.set_type_registry(std::move(registry));
}

RunnerResult Runner::compile(const RunnerRequest& request) const {
    RunnerResult result;
    result.stage = RunnerStage::kCompile;
    result.snapshot_path = request.snapshot_path;

    if (request.precompiled_plan.has_value()) {
        result.plan = request.precompiled_plan;
    } else {
        auto compile_result = compile_request(compiler_, request);
        result.plan = std::move(compile_result.plan);
        result.diagnostics = std::move(compile_result.diagnostics);
    }
    if (result.plan.has_value()) {
        append_diagnostics(result.diagnostics,
                           compiler::validate_execution_plan(*result.plan));
    }
    result.status = result.plan.has_value() &&
                            std::none_of(result.diagnostics.begin(),
                                         result.diagnostics.end(),
                                         is_error)
                        ? RunnerStatus::kSucceeded
                        : RunnerStatus::kCompileFailed;
    if (result.ok()) result.stage = RunnerStage::kComplete;
    return result;
}

RunnerResult Runner::run(const RunnerRequest& request) const {
    RunnerResult result;
    result.stage = RunnerStage::kRequestValidation;
    result.snapshot_path = request.snapshot_path;

    auto request_diagnostics = validate_run_request(request);
    if (!request_diagnostics.empty()) {
        result.status = RunnerStatus::kInvalidRequest;
        result.diagnostics = std::move(request_diagnostics);
        return result;
    }

    result = compile(request);
    if (!result.ok()) return result;
    if (!result.plan.has_value()) {
        result.stage = RunnerStage::kCompile;
        result.status = RunnerStatus::kCompileFailed;
        result.diagnostics.push_back(runner_error("OO-RUNNER-PLAN-001",
            "Compiler did not provide an execution plan", "plan",
            "Resolve compiler diagnostics before starting execution."));
        return result;
    }
    const auto& plan = result.plan.value();

    result.stage = RunnerStage::kRuntime;
    result.status = RunnerStatus::kRuntimeFailed;

    runtime::ResumeCheckpoint resume_checkpoint;
    auto resume_diagnostics = build_resume_checkpoint(request, plan, resume_checkpoint);
    if (!resume_diagnostics.empty()) {
        result.stage = RunnerStage::kRequestValidation;
        result.status = RunnerStatus::kInvalidRequest;
        append_diagnostics(result.diagnostics, std::move(resume_diagnostics));
        return result;
    }

    std::unique_ptr<cache::FileCacheStore> cache_store;
    if (!request.cache_root.empty()) {
        cache_store = std::make_unique<cache::FileCacheStore>(request.cache_root.string());
    }

    runtime::DAGExecutor executor;
    executor.set_node_executor_registry(request.node_executors);
    executor.set_contract_adapter_executor_registry(request.adapter_executors);

    runtime::NodeExecutorRegistry empty_language_executors;
    runtime::LanguageStateStore language_state;
    std::unique_ptr<runtime::BlueprintLanguageRuntime> language_runtime;
    if (!plan.language.empty()) {
        const auto& language_executors = request.node_executors != nullptr
            ? *request.node_executors : empty_language_executors;
        language_runtime = std::make_unique<runtime::BlueprintLanguageRuntime>(
            plan.language, language_executors, request.adapter_executors,
            language_state);
        executor.set_blueprint_language_runtime(language_runtime.get());
    }

    runtime::RunContext context(request.run_id, request.workflow_name);
    if (request.thread_pool != nullptr) context.set_thread_pool(request.thread_pool);
    if (request.resource_manager != nullptr) {
        context.set_resource_manager(request.resource_manager);
    }
    if (request.trace_config.has_value()) {
        context.set_trace_recorder(
            std::make_shared<trace::TraceRecorder>(*request.trace_config));
    }
    if (request.run_control) context.set_external_control(request.run_control);
    if (request.event_sink) context.set_event_sink(request.event_sink);
    if (request.debug_controller) context.set_debug_controller(request.debug_controller);
    if (cache_store != nullptr) context.set_cache_store(cache_store.get());
    if (!request.snapshot_path.empty()) context.set_run_snapshot_path(request.snapshot_path);
    if (!request.resume_snapshot_path.empty()) {
        context.set_resume_checkpoint(std::move(resume_checkpoint));
    }

    const auto seeded_payloads = seed_blueprint_node_payloads(
        request, plan, context);
    if (!seeded_payloads.ok()) {
        result.diagnostics.push_back(runner_error(
            "OO-RUNNER-PAYLOAD-001", seeded_payloads.message(),
            "blueprint_document.node_payloads",
            "Fix the node fixed payload before running."));
        result.execution.failed = 1;
        result.execution.all_succeeded = false;
        return result;
    }

    if (plan.simulation.enabled) {
        simulation::SimulationRuntime simulation_runtime;
        simulation_runtime.set_node_executor_registry(request.node_executors);
        simulation_runtime.set_adapter_executor_registry(request.adapter_executors);
        simulation_runtime.set_stateful_executor_registry(request.stateful_executors);
        simulation_runtime.set_blueprint_language_runtime(language_runtime.get());
        simulation_runtime.set_language_state_store(
            language_runtime ? &language_state : nullptr);
        auto simulation_result = simulation_runtime.execute(
            plan, context,
            request.simulation_options.value_or(simulation::SimulationRunOptions{}));
        result.execution = simulation_result.execution;
        result.simulation_status = std::move(simulation_result.simulation);
        if (!simulation_result.status.ok()) {
            result.diagnostics.push_back(runner_error(
                "OO-RUNNER-SIMULATION-001", simulation_result.status.message(),
                "simulation", "Fix the simulation event, clock, checkpoint, or executor contract."));
        }
    } else if (plan.execution_model ==
               blueprint::GraphExecutionModel::kHybridToken) {
        const auto seeded = seed_hybrid_control_payloads(request, plan, context);
        if (!seeded.ok()) {
            result.diagnostics.push_back(runner_error(
                "OO-RUNNER-HYBRID-PAYLOAD-001", seeded.message(),
                "blueprint_document.node_payloads",
                "Fix the Framework control-node payload before running."));
            result.execution.all_succeeded = false;
            result.execution.failed = 1;
            return result;
        }
        runtime::HybridTokenExecutor hybrid_executor(
            request.node_executors, request.adapter_executors, language_runtime.get());
        result.execution = hybrid_executor.execute(plan, context);
    } else {
        result.execution = executor.execute(plan, context);
    }
    append_diagnostics(result.diagnostics, context.diagnostic_sink().collect_all());
    result.snapshot_status = context.last_run_snapshot_status();
    result.trace_status = context.finalize_trace();
    result.trace_summary = context.trace_summary();

    if (!result.execution.all_succeeded &&
        !result.execution.completed_with_recovery) {
        result.stage = RunnerStage::kRuntime;
        result.status = RunnerStatus::kRuntimeFailed;
        return result;
    }
    if (!request.snapshot_path.empty() && result.snapshot_status.is_error()) {
        result.stage = RunnerStage::kSnapshot;
        result.status = RunnerStatus::kSnapshotFailed;
        return result;
    }
    if (result.trace_status.is_error()) {
        result.stage = RunnerStage::kTrace;
        result.status = RunnerStatus::kTraceFailed;
        result.diagnostics.push_back(runner_error(
            "OO-RUNNER-TRACE-001",
            result.trace_status.message(),
            "trace_config.output_path",
            "Fix the trace path or capacity; audit-critical trace loss is not accepted."));
        return result;
    }
    auto snapshot_diagnostics = validate_snapshot_consistency(request,
                                                              plan,
                                                              result.execution);
    if (!snapshot_diagnostics.empty()) {
        result.stage = RunnerStage::kSnapshot;
        result.status = RunnerStatus::kSnapshotFailed;
        result.snapshot_status = Status::Error(
            ErrorCode::kInternal,
            "RunSnapshot consistency validation failed");
        append_diagnostics(result.diagnostics, std::move(snapshot_diagnostics));
        return result;
    }

    result.stage = RunnerStage::kComplete;
    result.status = RunnerStatus::kSucceeded;
    return result;
}

RunnerResult Runner::resume(const RunnerRequest& request) const {
    if (!request.resume_snapshot_path.empty()) {
        return run(request);
    }

    RunnerResult result;
    result.stage = RunnerStage::kRequestValidation;
    result.status = RunnerStatus::kInvalidRequest;
    result.snapshot_path = request.snapshot_path;
    result.diagnostics.push_back(runner_error("OO-RUNNER-RESUME-000",
                                              "Runner::resume requires resume_snapshot_path",
                                              "resume_snapshot_path",
                                              "Pass the paused RunSnapshot to resume from."));
    return result;
}

}  // namespace api
}  // namespace openocean
