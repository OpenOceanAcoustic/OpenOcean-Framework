#include "openocean/process/protocol_worker_runtime.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <memory>
#include <nlohmann/json.hpp>
#include <optional>
#include <stdexcept>
#include <utility>
#include <vector>

#include "openocean/artifact/artifact_transport.hpp"
#include "openocean/artifact/shared_artifact_store.hpp"
#include "openocean/diagnostics/diagnostic.hpp"
#include "openocean/hashing/hash_builder.hpp"
#include "openocean/identity/semantic_value.hpp"
#include "openocean/io/json.hpp"
#include "openocean/process/plugin_data_plane.hpp"
#include "openocean/wire/stable_abi.hpp"

namespace openocean::process {

namespace {

using Json = nlohmann::json;

[[nodiscard]] bool contains_nul(std::string_view value) noexcept {
    return value.find('\0') != std::string_view::npos;
}

[[nodiscard]] Status protocol_error(ErrorCode code, std::string message, std::string field_path,
                                    std::string suggestion) {
    return Status::Error(code, std::move(message), "process.protocol_worker", {}, {},
                         std::move(field_path), std::move(suggestion));
}

[[nodiscard]] std::string payload_to_string(const ProtocolWorkerPayload& payload) {
    return std::string(payload.begin(), payload.end());
}

[[nodiscard]] Status validate_pin_id(std::string_view value, std::string field_path) {
    if (value.empty() || contains_nul(value)) {
        return protocol_error(ErrorCode::kInvalidArgument, "protocol worker pin id is invalid",
                              std::move(field_path),
                              "Use a non-empty pin id without embedded NUL bytes.");
    }
    return Status::Ok();
}

[[nodiscard]] Result<nlohmann::json> decode_payload(const ProtocolWorkerPayload& payload) {
    if (payload.empty()) return Result<nlohmann::json>::Ok(nlohmann::json::object());
    return io::parse_json(payload_to_string(payload));
}

[[nodiscard]] std::optional<ProtocolWorkerRuntimeSpec> spec_for_node(
    const ProtocolWorkerRuntimeOptions& options, const compiler::PlanNode& node) {
    const auto by_node = options.specs_by_node_id.find(node.node_id);
    if (by_node != options.specs_by_node_id.end()) return by_node->second;

    const auto by_executor = options.specs_by_executor_key.find(runtime::node_executor_key(node));
    if (by_executor != options.specs_by_executor_key.end()) {
        return by_executor->second;
    }

    const auto by_manifest = options.specs_by_manifest_node_id.find(node.manifest_node_id);
    if (by_manifest != options.specs_by_manifest_node_id.end()) return by_manifest->second;

    const auto by_default =
        options.specs_by_manifest_node_id.find(options.default_manifest_node_id);
    if (by_default != options.specs_by_manifest_node_id.end()) return by_default->second;

    return std::nullopt;
}

[[nodiscard]] const compiler::PlanPinContract* find_output_pin(
    const compiler::PlanNode& node, std::string_view output_pin_id) noexcept {
    const auto it = std::find_if(node.outputs.begin(), node.outputs.end(),
                                 [&](const auto& pin) { return pin.pin_id == output_pin_id; });
    return it == node.outputs.end() ? nullptr : &(*it);
}

void merge_json_overlay(Json& base, const Json& overlay) {
    if (!base.is_object() || !overlay.is_object()) {
        base = overlay;
        return;
    }
    for (const auto& [key, value] : overlay.items()) {
        auto it = base.find(key);
        if (it != base.end() && it->is_object() && value.is_object()) {
            merge_json_overlay(*it, value);
        } else {
            base[key] = value;
        }
    }
}

[[nodiscard]] ProtocolWorkerPayload json_payload(const Json& value) {
    const auto text = value.dump();
    return ProtocolWorkerPayload(text.begin(), text.end());
}

[[nodiscard]] std::optional<Json> parse_object_payload(const ProtocolWorkerPayload& payload) {
    const auto text = std::string(payload.begin(), payload.end());
    auto parsed = io::parse_json(text);
    if (!parsed.ok()) throw std::invalid_argument(parsed.status().message());
    if (!parsed.value().is_object()) return std::nullopt;
    return Json(std::move(parsed).value());
}

[[nodiscard]] ProtocolWorkerPayload overlay_payloads(const ProtocolWorkerPayload& base_payload,
                                                     const ProtocolWorkerPayload& overlay_payload) {
    auto base = parse_object_payload(base_payload);
    auto overlay = parse_object_payload(overlay_payload);
    if (!base.has_value() || !overlay.has_value()) return overlay_payload;
    merge_json_overlay(*base, *overlay);
    return json_payload(*base);
}

void record_process_trace(const runtime::RunContext& context, const compiler::PlanNode& node,
                          const ProtocolWorkerRuntimeSpec& spec, std::string name,
                          const ProtocolWorkerRuntimeResult* result = nullptr) {
    trace::TraceEvent event;
    event.channel = trace::TraceChannel::kProcess;
    event.importance = trace::TraceImportance::kAuditCritical;
    event.name = std::move(name);
    event.node_id = node.node_id;
    event.attributes.emplace("plugin_id", spec.pool_key.plugin_id);
    event.attributes.emplace("plugin_version", spec.pool_key.plugin_version);
    event.attributes.emplace("protocol", spec.worker.protocol_version);
    event.attributes.emplace("generation", std::to_string(spec.pool_key.generation));
    event.attributes.emplace("pooled", spec.use_pool ? "true" : "false");
    if (result != nullptr) {
        event.attributes.emplace("status", result->ok() ? "succeeded" : "failed");
        event.attributes.emplace("worker_id", result->process.worker_id);
        event.attributes.emplace("process_id", std::to_string(result->process.process_id));
        if (!result->ok()) event.attributes.emplace("error", result->status.message());
    }
    (void)context.record_trace_event(std::move(event));
}

[[nodiscard]] Result<ProtocolWorkerPayload> input_for_node(
    const ProtocolWorkerRuntimeOptions& options, const ProtocolWorkerRuntimeSpec& spec,
    const compiler::PlanNode& node, const runtime::RunContext& context) {
    const auto default_it = options.default_inputs_by_node_id.find(node.node_id);
    const auto default_payload = default_it == options.default_inputs_by_node_id.end()
                                     ? options.default_input_payload
                                     : default_it->second;
    const compiler::PlanPinContract* input = nullptr;
    for (const auto& candidate : node.inputs) {
        if (candidate.kind != blueprint::PinKind::kData) continue;
        if (input != nullptr) {
            return Result<ProtocolWorkerPayload>::Error(
                protocol_error(ErrorCode::kInvalidArgument,
                               "protocol worker node supports exactly one data input pin", "inputs",
                               "Use one Stable ABI payload input; exec pins stay on the Framework "
                               "control plane."));
        }
        input = &candidate;
    }
    if (input == nullptr) {
        return Result<ProtocolWorkerPayload>::Ok(default_payload);
    }
    if (input->pin_id != spec.input_pin_id) {
        return Result<ProtocolWorkerPayload>::Error(protocol_error(
            ErrorCode::kInvalidArgument, "protocol worker input pin does not match runtime spec",
            "input_pin_id",
            "Set ProtocolWorkerRuntimeSpec::input_pin_id to the compiled input pin."));
    }

    if (context.has_data(node.node_id, input->pin_id, input->schema_id, input->type_id)) {
        auto materialized =
            context.get_data(node.node_id, input->pin_id, input->schema_id, input->type_id);
        materialized = overlay_payloads(default_payload, materialized);
        return Result<ProtocolWorkerPayload>::Ok(std::move(materialized));
    }

    const auto bindings = context.data_input_bindings(node.node_id);
    const auto binding_it =
        std::find_if(bindings.begin(), bindings.end(),
                     [&](const auto& binding) { return binding.target_pin_id == input->pin_id; });
    if (binding_it == bindings.end()) {
        if (default_it != options.default_inputs_by_node_id.end()) {
            return Result<ProtocolWorkerPayload>::Ok(default_it->second);
        }
        return Result<ProtocolWorkerPayload>::Error(protocol_error(
            ErrorCode::kMissingDependency, "protocol worker input has no upstream data binding",
            "edges", "Connect the process worker input pin or provide a default input."));
    }
    if (!context.has_data(binding_it->source_node_id, binding_it->source_pin_id,
                          binding_it->schema_id, binding_it->source_type_id)) {
        return Result<ProtocolWorkerPayload>::Error(protocol_error(
            ErrorCode::kMissingDependency, "protocol worker upstream payload is missing", "data",
            "Ensure the upstream node writes the protocol worker input payload."));
    }
    return Result<ProtocolWorkerPayload>::Ok(
        context.get_data(binding_it->source_node_id, binding_it->source_pin_id,
                         binding_it->schema_id, binding_it->source_type_id));
}

void emit_protocol_diagnostic(runtime::RunContext& context, const compiler::PlanNode& node,
                              const Status& status) {
    diagnostics::Diagnostic diagnostic;
    diagnostic.severity = diagnostics::Severity::kError;
    diagnostic.code = "OO-PROCESS-WORKER-001";
    if (status.code() == ErrorCode::kTimeout) diagnostic.code = "OO-PROCESS-WORKER-TIMEOUT-001";
    if (status.code() == ErrorCode::kPluginVersionMismatch) {
        diagnostic.code = "OO-PROCESS-WORKER-PROTOCOL-001";
    }
    if (status.code() == ErrorCode::kJsonSyntax || status.code() == ErrorCode::kParseError ||
        status.code() == ErrorCode::kTypeMismatch) {
        diagnostic.code = "OO-PROCESS-WORKER-PROTOCOL-002";
    }
    if (status.code() == ErrorCode::kResourceExhausted) {
        diagnostic.code = "OO-PROCESS-WORKER-RESOURCE-001";
    }
    if (status.code() == ErrorCode::kInvalidArgument) {
        diagnostic.code = "OO-PROCESS-WORKER-SPEC-001";
    }
    diagnostic.message = status.message();
    diagnostic.run_id = context.run_id();
    diagnostic.node_id = node.node_id;
    diagnostic.pin_id = status.pin_id();
    diagnostic.field_path = status.field_path();
    diagnostic.suggestion = status.suggestion();
    context.diagnostic_sink().emit(std::move(diagnostic));
}

void emit_worker_console_diagnostics(runtime::RunContext& context, const compiler::PlanNode& node,
                                     const ProtocolWorkerPayload& payload) {
    constexpr std::size_t kMaxDiagnostics = 64U;
    constexpr std::size_t kMaxMessageBytes = 4096U;
    const auto parsed = parse_object_payload(payload);
    if (!parsed.has_value()) return;
    const auto it = parsed->find("diagnostics");
    if (it == parsed->end() || !it->is_array()) return;

    std::size_t emitted = 0;
    for (const auto& item : *it) {
        if (emitted >= kMaxDiagnostics) break;
        if (!item.is_object()) continue;
        auto message = item.value("message", std::string{});
        if (message.empty()) continue;
        if (message.size() > kMaxMessageBytes) {
            message.resize(kMaxMessageBytes);
        }

        diagnostics::Diagnostic diagnostic;
        const auto severity = item.value("severity", "info");
        if (severity == "debug")
            diagnostic.severity = diagnostics::Severity::kDebug;
        else if (severity == "warning")
            diagnostic.severity = diagnostics::Severity::kWarning;
        else if (severity == "error")
            diagnostic.severity = diagnostics::Severity::kError;
        else if (severity == "fatal")
            diagnostic.severity = diagnostics::Severity::kFatal;
        else
            diagnostic.severity = diagnostics::Severity::kInfo;
        diagnostic.code = item.value("code", "OO-PROCESS-WORKER-CONSOLE-001");
        if (diagnostic.code.empty()) diagnostic.code = "OO-PROCESS-WORKER-CONSOLE-001";
        diagnostic.message = std::move(message);
        diagnostic.run_id = context.run_id();
        diagnostic.node_id = node.node_id;
        context.diagnostic_sink().emit(std::move(diagnostic));
        ++emitted;
    }
}

[[nodiscard]] std::vector<runtime::ExecutorKey> manifest_ids(
    const ProtocolWorkerRuntimeOptions& options) {
    std::vector<runtime::ExecutorKey> ids;
    ids.reserve(options.specs_by_executor_key.size() + options.specs_by_manifest_node_id.size() +
                1U);
    for (const auto& [id, _] : options.specs_by_executor_key) {
        if (!id.empty()) ids.push_back(id);
    }
    for (const auto& [id, _] : options.specs_by_manifest_node_id) {
        if (!id.empty()) ids.push_back(runtime::ExecutorKey::builtin(id));
    }
    if (ids.empty() && !options.default_manifest_node_id.empty()) {
        ids.push_back(runtime::ExecutorKey::builtin(options.default_manifest_node_id));
    }
    std::sort(ids.begin(), ids.end());
    ids.erase(std::unique(ids.begin(), ids.end()), ids.end());
    return ids;
}

}  // namespace

Status validate_protocol_worker_runtime_spec(const ProtocolWorkerRuntimeSpec& spec) {
    auto status = validate_process_pool_key(spec.pool_key);
    if (!status.ok()) return status;
    status = validate_process_worker_spec(spec.worker);
    if (!status.ok()) return status;
    status = validate_pin_id(spec.input_pin_id, "input_pin_id");
    if (!status.ok()) return status;
    status = validate_pin_id(spec.output_pin_id, "output_pin_id");
    if (!status.ok()) return status;

    if (spec.pool_key.protocol_version != spec.worker.protocol_version) {
        return protocol_error(
            ErrorCode::kPluginVersionMismatch,
            "protocol worker key and spec protocol versions differ", "protocol_version",
            "Use one protocol version for the ProcessPoolKey and ProcessWorkerSpec.");
    }
    if (spec.pool_key.cache_identity != spec.worker.cache_identity) {
        return protocol_error(
            ErrorCode::kInvalidArgument, "protocol worker key and spec cache identities differ",
            "cache_identity", "Use the same stable worker contract identity in key and spec.");
    }
    if (spec.pool_key.executable_digest != spec.worker.executable_digest) {
        return protocol_error(ErrorCode::kInvalidArgument,
                              "protocol worker key and spec executable digests differ",
                              "executable_digest",
                              "Hash the executable once and use the same digest in key and spec.");
    }
    if (spec.pool_key.environment_fingerprint != spec.worker.environment_fingerprint) {
        return protocol_error(ErrorCode::kInvalidArgument,
                              "protocol worker key and spec environment fingerprints differ",
                              "environment_fingerprint",
                              "Use the same environment fingerprint in key and spec.");
    }
    return Status::Ok();
}

std::string protocol_worker_effective_cache_identity(const ProcessPoolKey& key) {
    const auto digest = key.semantic_digest();
    if (!digest.ok()) throw std::invalid_argument(digest.status().message());
    return std::string("process-worker.v2:") + digest.value().to_hex();
}

std::map<std::string, std::string> protocol_worker_snapshot_attributes(
    const ProtocolWorkerRuntimeSpec& spec, const ProcessRunResult& result, bool pooled) {
    auto attributes = process_pool_snapshot_attributes(spec.pool_key, result);
    for (const auto& [key, value] : spec.snapshot_attributes) {
        if (!key.empty()) attributes[key] = value;
    }
    attributes["process.pool.enabled"] = pooled ? "true" : "false";
    attributes["process.worker.protocol"] = spec.pool_key.protocol_version;
    attributes["process.worker.cache_identity"] = spec.pool_key.cache_identity;
    attributes["process.worker.executable_digest"] = spec.pool_key.executable_digest;
    attributes["process.worker.environment_fingerprint"] = spec.pool_key.environment_fingerprint;
    attributes["process.worker.plugin_id"] = spec.pool_key.plugin_id;
    attributes["process.worker.plugin_version"] = spec.pool_key.plugin_version;
    attributes["process.worker.abi_version"] = spec.pool_key.abi_version;
    attributes["process.worker.manifest_node_id"] = spec.pool_key.manifest_node_id;
    attributes["process.worker.stderr_bytes"] = std::to_string(result.stderr_text.size());
    PluginDataPlaneFacts data_plane;
    data_plane.worker = spec.pool_key;
    auto materialized = materialize_plugin_data_plane(data_plane);
    if (materialized.ok()) {
        for (const auto& [key, value] : materialized.snapshot_attributes) {
            attributes[key] = value;
        }
    }
    return attributes;
}

namespace {

[[nodiscard]] std::optional<wire::PayloadEnvelope> merge_stable_envelope_attributes(
    const Json& envelope_json, std::map<std::string, std::string>& attributes) {
    auto envelope = wire::payload_envelope_from_json_object(envelope_json);
    if (envelope.is_error()) return std::nullopt;
    for (const auto& [key, value] :
         plugin_data_plane_envelope_attributes(envelope.value(), "process.worker.output")) {
        attributes[key] = value;
    }
    return envelope.value();
}

[[nodiscard]] std::map<std::string, std::string> protocol_output_attributes(
    const ProtocolWorkerRuntimeSpec& spec, const ProtocolWorkerPayload& output_payload) {
    std::map<std::string, std::string> attributes;
    const auto text = payload_to_string(output_payload);
    auto decoded = io::parse_json(text);
    if (!decoded.ok()) throw std::invalid_argument(decoded.status().message());
    Json parsed = std::move(decoded).value();
    if (!parsed.is_object()) return attributes;

    std::optional<wire::PayloadEnvelope> output_envelope;
    if (parsed.value("kind", "") == wire::kPayloadEnvelopeKind) {
        output_envelope = merge_stable_envelope_attributes(parsed, attributes);
    } else if (parsed.contains("envelope") && parsed.at("envelope").is_object()) {
        output_envelope = merge_stable_envelope_attributes(parsed.at("envelope"), attributes);
    }

    Json descriptor_json;
    std::optional<artifact::ArtifactDescriptor> output_artifact;
    if (parsed.contains("descriptor") && parsed.at("descriptor").is_object()) {
        descriptor_json = parsed.at("descriptor");
    } else if (parsed.contains("artifact") && parsed.contains("transport")) {
        descriptor_json = parsed;
    }

    if (!descriptor_json.is_null()) {
        auto descriptor = artifact::artifact_descriptor_from_json_object(descriptor_json);
        if (descriptor.ok()) {
            output_artifact = descriptor.value();
            if (artifact::is_shared_memory_descriptor(descriptor.value())) {
                for (const auto& [key, value] :
                     artifact::shared_artifact_snapshot_attributes(descriptor.value())) {
                    attributes["process.worker.output." + key] = value;
                }
            }
        }
    }

    const auto export_it = parsed.find("export_record");
    if (export_it != parsed.end() && export_it->is_object()) {
        const auto relative_path = export_it->value("relative_path", std::string{});
        const auto sha256 = export_it->value("sha256", std::string{});
        if (!relative_path.empty() && relative_path.size() <= 1024U &&
            !contains_nul(relative_path)) {
            attributes["process.worker.output.export.relative_path"] = relative_path;
        }
        const auto bytes_it = export_it->find("bytes");
        if (bytes_it != export_it->end() && bytes_it->is_number_unsigned()) {
            attributes["process.worker.output.export.bytes"] =
                std::to_string(bytes_it->get<std::uint64_t>());
        }
        if (sha256.size() == 64U && !contains_nul(sha256)) {
            attributes["process.worker.output.export.sha256"] = sha256;
        }
    }

    if (output_envelope.has_value() || output_artifact.has_value()) {
        PluginDataPlaneFacts data_plane;
        data_plane.worker = spec.pool_key;
        if (output_envelope.has_value()) data_plane.output_envelope = *output_envelope;
        if (output_artifact.has_value()) {
            data_plane.output_artifacts.push_back(std::move(*output_artifact));
        }
        auto materialized = materialize_plugin_data_plane(data_plane);
        if (materialized.ok()) {
            for (const auto& [key, value] : materialized.snapshot_attributes) {
                attributes[key] = value;
            }
        }
    }
    return attributes;
}

}  // namespace

ProtocolWorkerRuntimeResult ProtocolWorkerRuntime::run(
    const ProtocolWorkerRuntimeSpec& spec, const ProtocolWorkerPayload& input_payload,
    std::string request_id, std::string run_id, std::string node_id,
    ProcessPoolManager* pool_manager, concurrency::CancellationToken cancellation) const {
    ProtocolWorkerRuntimeResult result;
    result.pooled = spec.use_pool;

    auto status = validate_protocol_worker_runtime_spec(spec);
    if (!status.ok()) {
        result.status = std::move(status);
        return result;
    }
    if (request_id.empty() || contains_nul(request_id)) {
        result.status =
            protocol_error(ErrorCode::kInvalidArgument, "protocol worker request_id is invalid",
                           "request_id", "Use a non-empty request id without embedded NUL bytes.");
        return result;
    }
    if (node_id.empty() || contains_nul(node_id)) {
        result.status =
            protocol_error(ErrorCode::kInvalidArgument, "protocol worker node_id is invalid",
                           "node_id", "Use a non-empty node id without embedded NUL bytes.");
        return result;
    }
    if (run_id.empty() || contains_nul(run_id)) {
        result.status =
            protocol_error(ErrorCode::kInvalidArgument, "protocol worker run_id is invalid",
                           "run_id", "Use a non-empty stable run id without embedded NUL bytes.");
        return result;
    }

    auto normalized = decode_payload(input_payload);
    if (normalized.is_error()) {
        result.status = protocol_error(
            ErrorCode::kJsonSyntax, "protocol worker input payload is not valid JSON", "payload",
            "Send a bounded UTF-8 JSON value or an Artifact descriptor payload.");
        return result;
    }

    ProcessRunRequest request;
    request.cancellation = cancellation;
    request.request_id = std::move(request_id);
    request.run_id = std::move(run_id);
    request.node_id = std::move(node_id);
    request.payload = std::move(normalized).value();
    request.timeout = spec.worker.run_timeout;

    auto execute_with_pool = [&](ProcessPoolManager& pool) -> ProtocolWorkerRuntimeResult {
        auto lease = pool.acquire(spec.pool_key, spec.worker, cancellation);
        if (lease.is_error()) {
            ProtocolWorkerRuntimeResult out;
            out.pooled = spec.use_pool;
            out.status = lease.status();
            return out;
        }
        auto process_result = lease.value().run(request);
        ProtocolWorkerRuntimeResult out;
        out.pooled = spec.use_pool;
        out.process = std::move(process_result);
        out.status = out.process.status;
        if (!out.status.ok()) return out;
        if (!out.process.payload) {
            out.status =
                Status::Error(ErrorCode::kInternal, "worker omitted structured response payload");
            return out;
        }
        out.output_payload = json_payload(*out.process.payload);
        return out;
    };

    if (spec.use_pool) {
        if (pool_manager == nullptr) {
            result.status = protocol_error(
                ErrorCode::kInvalidArgument,
                "protocol worker pooling requires a ProcessPoolManager", "pool_manager",
                "Pass a live ProcessPoolManager or disable pooling for one-shot execution.");
            return result;
        }
        return execute_with_pool(*pool_manager);
    }

    ProcessPoolPolicy one_shot_policy;
    one_shot_policy.max_workers = 1;
    one_shot_policy.lease_timeout = spec.worker.control_timeout;
    one_shot_policy.idle_ttl = std::chrono::milliseconds{1};
    one_shot_policy.max_requests_per_worker = 1;
    one_shot_policy.reset_after_run = false;
    ProcessPoolManager one_shot_pool(one_shot_policy,
                                     pool_manager ? pool_manager->worker_budget() : nullptr,
                                     pool_manager ? pool_manager->budget_owner() : nullptr);
    auto one_shot_result = execute_with_pool(one_shot_pool);
    one_shot_result.pooled = false;
    one_shot_pool.shutdown();
    return one_shot_result;
}

Result<ProtocolWorkerSimulationSession> ProtocolWorkerSimulationSession::open(
    const ProtocolWorkerRuntimeSpec& spec, ProcessPoolManager& pool, std::string run_id,
    std::string node_id, std::string init_payload_json,
    concurrency::CancellationToken cancellation) {
    auto payload = io::parse_json(init_payload_json);
    if (!payload.ok()) return Result<ProtocolWorkerSimulationSession>::Error(payload.status());
    return open_value(spec, pool, std::move(run_id), std::move(node_id), payload.value(),
                      std::move(cancellation));
}
Result<ProtocolWorkerSimulationSession> ProtocolWorkerSimulationSession::open_value(
    const ProtocolWorkerRuntimeSpec& spec, ProcessPoolManager& pool, std::string run_id,
    std::string node_id, const nlohmann::json& initial_payload,
    concurrency::CancellationToken cancellation) {
    auto bounded = io::validate_json(initial_payload, {.max_bytes = spec.worker.max_message_bytes});
    if (!bounded.ok()) return Result<ProtocolWorkerSimulationSession>::Error(bounded);
    if (spec.worker.protocol_version != kProcessWorkerProtocolV4 ||
        spec.pool_key.protocol_version != kProcessWorkerProtocolV4 || run_id.empty() ||
        node_id.empty() || contains_nul(run_id) || contains_nul(node_id)) {
        return Result<ProtocolWorkerSimulationSession>::Error(
            ErrorCode::kInvalidArgument,
            "stateful process session requires v4 protocol and valid run/node ids");
    }
    auto lease = pool.acquire(spec.pool_key, spec.worker, cancellation);
    if (!lease.ok()) return Result<ProtocolWorkerSimulationSession>::Error(lease.status());
    ProtocolWorkerSimulationSession session;
    session.cancellation_ = std::move(cancellation);
    session.lease_ = std::move(lease.value());
    session.run_id_ = std::move(run_id);
    session.node_id_ = std::move(node_id);
    auto initialized = session.command(Operation::kInitialize, initial_payload);
    if (!initialized.ok()) {
        session.lease_.invalidate();
        return Result<ProtocolWorkerSimulationSession>::Error(initialized.status);
    }
    return Result<ProtocolWorkerSimulationSession>::Ok(std::move(session));
}

ProcessRunResult ProtocolWorkerSimulationSession::command(Operation operation,
                                                          const nlohmann::json& payload) {
    ProcessRunRequest request;
    request.cancellation = cancellation_;
    auto request_identity = identity::fingerprint_value(
        "openocean.protocol_worker_request.v2",
        nlohmann::json{{"run_id", run_id_}, {"node_id", node_id_}, {"sequence", ++sequence_}});
    if (!request_identity.ok()) throw std::runtime_error(request_identity.status().message());
    request.request_id = request_identity.value().to_hex();
    request.run_id = run_id_;
    request.node_id = node_id_;
    switch (operation) {
        case Operation::kInitialize:
            request.command = "sim_init";
            break;
        case Operation::kActivate:
            request.command = "sim_activate";
            break;
        case Operation::kCheckpoint:
            request.command = "sim_checkpoint";
            break;
        case Operation::kRestore:
            request.command = "sim_restore";
            break;
        case Operation::kFinalize:
            request.command = "sim_finalize";
            break;
    }
    request.payload = payload;
    auto result = lease_.run(request);
    if (!result.ok()) lease_.invalidate();
    return result;
}

namespace {
ProcessRunResult legacy_process_result(ProcessRunResult result) {
    if (result.payload) result.payload_json = result.payload->dump();
    return result;
}
}  // namespace
ProcessRunResult ProtocolWorkerSimulationSession::activate(std::string payload_json) {
    auto payload = io::parse_json(payload_json);
    if (!payload.ok()) {
        ProcessRunResult result;
        result.status = payload.status();
        return result;
    }
    return legacy_process_result(activate_value(payload.value()));
}
ProcessRunResult ProtocolWorkerSimulationSession::activate_value(const nlohmann::json& payload) {
    return command(Operation::kActivate, payload);
}
ProcessRunResult ProtocolWorkerSimulationSession::checkpoint() {
    return legacy_process_result(checkpoint_value());
}
ProcessRunResult ProtocolWorkerSimulationSession::checkpoint_value() {
    return command(Operation::kCheckpoint, nlohmann::json::object());
}
ProcessRunResult ProtocolWorkerSimulationSession::restore(std::string payload_json) {
    auto payload = io::parse_json(payload_json);
    if (!payload.ok()) {
        ProcessRunResult result;
        result.status = payload.status();
        return result;
    }
    return legacy_process_result(restore_value(payload.value()));
}
ProcessRunResult ProtocolWorkerSimulationSession::restore_value(const nlohmann::json& payload) {
    return command(Operation::kRestore, payload);
}

ProcessRunResult ProtocolWorkerSimulationSession::finalize() {
    if (finalized_) {
        ProcessRunResult result;
        result.status = protocol_error(ErrorCode::kInvalidArgument,
                                       "simulation worker session is already finalized", "session",
                                       "Finalize a session only once.");
        return result;
    }
    auto result = command(Operation::kFinalize, nlohmann::json::object());
    finalized_ = true;
    return result;
}

namespace {

class ProcessStatefulExecutor final : public simulation::StatefulExecutor {
public:
    ProcessStatefulExecutor(ProtocolWorkerRuntimeSpec spec, ProcessPoolManager* pool,
                            std::string run_id, std::string instance_id,
                            concurrency::CancellationToken cancellation)
        : spec_(std::move(spec)),
          pool_(pool),
          run_id_(std::move(run_id)),
          instance_id_(std::move(instance_id)),
          cancellation_(std::move(cancellation)) {}

    Result<simulation::ActivationResult> activate(const simulation::SimulationEvent& event,
                                                  runtime::RunContext& context) override {
        cancellation_ = context.cancellation_token();
        if (session_) session_->set_cancellation_token(cancellation_);
        auto status = ensure_session();
        if (!status.ok()) return Result<simulation::ActivationResult>::Error(status);
        if (!session_)
            return Result<simulation::ActivationResult>::Error(Status::Error(
                ErrorCode::kInternal, "successful initialization produced no worker session"));
        const std::string payload(event.payload.begin(), event.payload.end());
        auto decoded = io::parse_json(payload.empty() ? "{}" : payload);
        if (!decoded.ok()) return Result<simulation::ActivationResult>::Error(decoded.status());
        auto response = session_->activate_value(decoded.value());
        if (!response.ok()) return Result<simulation::ActivationResult>::Error(response.status);
        if (!response.payload)
            return Result<simulation::ActivationResult>::Error(ErrorCode::kInternal,
                                                               "worker output is missing");
        auto digest =
            identity::fingerprint_value("openocean.simulation_worker_output.v3", *response.payload);
        if (!digest.ok()) return Result<simulation::ActivationResult>::Error(digest.status());
        state_digest_ = digest.value();
        simulation::ActivationResult result;
        result.output_digest = state_digest_.to_hex();
        result.state_digest = state_digest_;
        return Result<simulation::ActivationResult>::Ok(std::move(result));
    }

    hashing::Digest state_digest() const override { return state_digest_; }

    Result<simulation::StateCheckpointPayload> checkpoint() const override {
        if (!session_.has_value())
            return Result<simulation::StateCheckpointPayload>::Error(
                ErrorCode::kInvalidArgument, "stateful process session is not initialized");
        auto response = session_->checkpoint_value();
        if (!response.ok())
            return Result<simulation::StateCheckpointPayload>::Error(response.status);
        if (!response.payload)
            return Result<simulation::StateCheckpointPayload>::Error(
                ErrorCode::kInternal, "worker checkpoint is missing");
        const auto& checkpoint_json = *response.payload;
        if (!checkpoint_json.is_object() || !checkpoint_json.contains("schema_id") ||
            !checkpoint_json.contains("schema_version") || !checkpoint_json.contains("state") ||
            !checkpoint_json.contains("digest") || !checkpoint_json.at("state").is_string() ||
            !checkpoint_json.at("digest").is_string()) {
            return Result<simulation::StateCheckpointPayload>::Error(
                ErrorCode::kParseError, "v4 worker checkpoint payload is malformed");
        }
        hashing::HashBuilder state_builder;
        state_builder.update(checkpoint_json.at("state").get<std::string>());
        if (state_builder.finalize().to_hex() != checkpoint_json.at("digest").get<std::string>()) {
            return Result<simulation::StateCheckpointPayload>::Error(
                ErrorCode::kPluginError, "v4 worker checkpoint digest mismatch");
        }
        const auto encoded = checkpoint_json.dump();
        std::vector<std::uint8_t> bytes(encoded.begin(), encoded.end());
        hashing::HashBuilder builder;
        builder.update(bytes.data(), bytes.size());
        return Result<simulation::StateCheckpointPayload>::Ok(
            {"openocean.process_worker.v4.state", 1, std::move(bytes), builder.finalize()});
    }

    Status restore(const simulation::StateCheckpointPayload& payload) override {
        auto status = payload.validate();
        if (!status.ok()) return status;
        status = ensure_session();
        if (!status.ok()) return status;
        if (!session_)
            return Status::Error(ErrorCode::kInternal,
                                 "successful initialization produced no worker session");
        const std::string encoded(payload.bytes.begin(), payload.bytes.end());
        auto decoded = io::parse_json(encoded);
        if (!decoded.ok()) return decoded.status();
        auto response = session_->restore_value(decoded.value());
        if (!response.ok()) return response.status;
        state_digest_ = payload.digest;
        return Status::Ok();
    }

    Status finalize() override {
        if (!session_.has_value()) return Status::Ok();
        auto response = session_->finalize();
        session_.reset();
        return response.status;
    }

private:
    Status ensure_session() {
        if (session_.has_value()) return Status::Ok();
        if (pool_ == nullptr)
            return Status::Error(ErrorCode::kInvalidArgument, "stateful process pool is missing");
        auto opened = ProtocolWorkerSimulationSession::open_value(
            spec_, *pool_, run_id_, instance_id_, nlohmann::json::object(), cancellation_);
        if (!opened.ok()) return opened.status();
        session_ = std::move(opened.value());
        return Status::Ok();
    }

    ProtocolWorkerRuntimeSpec spec_;
    ProcessPoolManager* pool_ = nullptr;
    std::string run_id_;
    std::string instance_id_;
    concurrency::CancellationToken cancellation_;
    mutable std::optional<ProtocolWorkerSimulationSession> session_;
    hashing::Digest state_digest_;
};

}  // namespace

Status install_protocol_worker_stateful_executor(
    simulation::StatefulExecutorFactoryRegistry& registry, const ProtocolWorkerRuntimeSpec& spec,
    ProcessPoolManager& pool_manager, std::string run_id,
    concurrency::CancellationToken cancellation) {
    auto status = validate_protocol_worker_runtime_spec(spec);
    if (!status.ok()) return status;
    if (spec.worker.protocol_version != kProcessWorkerProtocolV4 || run_id.empty()) {
        return protocol_error(ErrorCode::kPluginVersionMismatch,
                              "stateful executor requires process_worker.v4 and a run id",
                              "protocol_version",
                              "Publish a v4 worker for scheduled stateful execution.");
    }
    auto counter = std::make_shared<std::atomic<std::uint64_t>>(0);
    return registry.register_factory(
        runtime::ExecutorKey::qualified(spec.pool_key.plugin_id, spec.pool_key.plugin_version,
                                        spec.pool_key.manifest_node_id),
        [spec, &pool_manager, run_id = std::move(run_id), counter,
         cancellation = std::move(cancellation)]() mutable {
            const auto serial = counter->fetch_add(1, std::memory_order_relaxed) + 1;
            return std::make_unique<ProcessStatefulExecutor>(
                spec, &pool_manager, run_id,
                spec.pool_key.manifest_node_id + "." + std::to_string(serial), cancellation);
        });
}

Status install_protocol_worker_node_executor(runtime::NodeExecutorRegistry& registry,
                                             ProtocolWorkerRuntimeOptions options) {
    if (options.default_manifest_node_id.empty()) {
        return protocol_error(ErrorCode::kInvalidArgument,
                              "default protocol worker manifest node id is empty",
                              "default_manifest_node_id",
                              "Provide the manifest_node_id used by process worker nodes.");
    }

    auto executor_options = std::make_shared<ProtocolWorkerRuntimeOptions>(std::move(options));
    auto executor = [executor_options](const compiler::PlanNode& node,
                                       runtime::RunContext& context) {
        auto spec = spec_for_node(*executor_options, node);
        if (!spec.has_value()) {
            auto status = protocol_error(
                ErrorCode::kInvalidArgument,
                "no ProtocolWorkerRuntimeSpec registered for process worker node",
                "protocol_worker_spec",
                "Register a ProtocolWorkerRuntimeSpec by node_id or manifest_node_id.");
            emit_protocol_diagnostic(context, node, status);
            throw std::runtime_error(status.message());
        }

        auto spec_status = validate_protocol_worker_runtime_spec(*spec);
        if (!spec_status.ok()) {
            emit_protocol_diagnostic(context, node, spec_status);
            throw std::runtime_error(spec_status.message());
        }
        if (spec->pool_key.manifest_node_id != node.manifest_node_id) {
            auto status = protocol_error(
                ErrorCode::kInvalidArgument,
                "protocol worker pool key manifest_node_id does not match PlanNode",
                "manifest_node_id", "Use the compiled manifest node id in ProcessPoolKey.");
            emit_protocol_diagnostic(context, node, status);
            throw std::runtime_error(status.message());
        }
        if (node.plugin_id != spec->pool_key.plugin_id ||
            node.plugin_version != spec->pool_key.plugin_version ||
            node.abi_version != spec->pool_key.abi_version) {
            auto status = protocol_error(
                ErrorCode::kInvalidArgument,
                "protocol worker PlanNode version facts do not match ProcessPoolKey", "version",
                "Keep plugin_id, plugin_version and abi_version aligned with the pool key.");
            emit_protocol_diagnostic(context, node, status);
            throw std::runtime_error(status.message());
        }

        const auto expected_cache_identity =
            protocol_worker_effective_cache_identity(spec->pool_key);
        if (executor_options->require_cache_identity &&
            node.adapter_id != expected_cache_identity) {
            auto status = protocol_error(
                ErrorCode::kInvalidArgument,
                "protocol worker cache identity must match PlanNode adapter_id", "adapter_id",
                "Set PlanNode::adapter_id to protocol_worker_effective_cache_identity(key) so "
                "cache keys include worker version, executable, environment and generation facts.");
            emit_protocol_diagnostic(context, node, status);
            throw std::runtime_error(status.message());
        }

        const auto* output = find_output_pin(node, spec->output_pin_id);
        if (output == nullptr) {
            auto status = protocol_error(
                ErrorCode::kInvalidArgument,
                "protocol worker output pin is not declared by the plan node", "output_pin_id",
                "Declare ProtocolWorkerRuntimeSpec::output_pin_id on the ExecutionPlan node.");
            emit_protocol_diagnostic(context, node, status);
            throw std::runtime_error(status.message());
        }

        auto input = input_for_node(*executor_options, *spec, node, context);
        if (input.is_error()) {
            auto status = input.status();
            emit_protocol_diagnostic(context, node, status);
            throw std::runtime_error(status.message());
        }

        ProtocolWorkerRuntime runtime;
        record_process_trace(context, node, *spec, "process.worker.requested");
        auto result = runtime.run(*spec, input.value(), context.run_id() + ":" + node.node_id,
                                  context.run_id(), node.node_id, executor_options->pool_manager,
                                  context.cancellation_token());
        record_process_trace(context, node, *spec,
                             result.ok() ? "process.worker.completed" : "process.worker.failed",
                             &result);
        context.merge_node_provenance_attributes(
            node.node_id,
            protocol_worker_snapshot_attributes(*spec, result.process, result.pooled));
        if (!result.ok()) {
            emit_protocol_diagnostic(context, node, result.status);
            throw std::runtime_error(result.status.message());
        }
        context.merge_node_provenance_attributes(
            node.node_id, protocol_output_attributes(*spec, result.output_payload));
        emit_worker_console_diagnostics(context, node, result.output_payload);
        context.put_data(node.node_id, output->pin_id, output->schema_id, output->type_id,
                         std::move(result.output_payload));
    };

    for (const auto& manifest_id : manifest_ids(*executor_options)) {
        if (!registry.register_executor(manifest_id, executor, concurrency::TaskKind::kIoBound)) {
            return protocol_error(ErrorCode::kInvalidArgument,
                                  "protocol worker manifest_node_id is already registered",
                                  "manifest_node_id",
                                  "Use a unique process worker manifest_node_id per registry.");
        }
    }
    return Status::Ok();
}

}  // namespace openocean::process
