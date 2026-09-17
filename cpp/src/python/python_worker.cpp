#include "openocean/python/python_worker.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <limits>
#include <map>
#include <memory>
#include <nlohmann/json.hpp>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <utility>

#include "openocean/diagnostics/severity.hpp"
#include "openocean/identity/semantic_value.hpp"
#include "openocean/io/json.hpp"
#include "openocean/process/one_shot_process.hpp"
#include "openocean/resource/scoped_temp_dir.hpp"
#include "python_codec.hpp"
#include "python_embedded_artifacts.hpp"
#include "python_environment.hpp"
#include "python_execution.hpp"
#include "python_payload.hpp"
#include "python_support.hpp"
namespace openocean::python {
namespace detail {
[[nodiscard]] std::string status_code_for_python_status(const Status& status) {
    switch (status.code()) {
        case ErrorCode::kTimeout:
            return "OO-PYTHON-TIMEOUT-001";
        case ErrorCode::kPluginError:
            return "OO-PYTHON-EXIT-001";
        case ErrorCode::kPluginVersionMismatch:
            return "OO-PYTHON-PROTOCOL-001";
        case ErrorCode::kJsonSyntax:
        case ErrorCode::kParseError:
        case ErrorCode::kTypeMismatch:
        case ErrorCode::kFieldMissing:
            return "OO-PYTHON-PROTOCOL-002";
        case ErrorCode::kInvalidArgument:
            return "OO-PYTHON-SPEC-001";
        case ErrorCode::kResourceExhausted:
            return "OO-PYTHON-RESOURCE-001";
        case ErrorCode::kFileNotFound:
            return "OO-PYTHON-FILE-001";
        case ErrorCode::kIoError:
            return "OO-PYTHON-IO-001";
        default:
            return "OO-PYTHON-RUNTIME-001";
    }
}

void emit_python_diagnostic(runtime::RunContext& context, const compiler::PlanNode& node,
                            const Status& status) {
    diagnostics::Diagnostic diagnostic;
    diagnostic.severity = diagnostics::Severity::kError;
    diagnostic.code = status_code_for_python_status(status);
    diagnostic.message = status.message();
    diagnostic.run_id = context.run_id();
    diagnostic.node_id = node.node_id;
    diagnostic.pin_id = status.pin_id();
    diagnostic.field_path = status.field_path();
    diagnostic.suggestion = status.suggestion();
    context.diagnostic_sink().emit(std::move(diagnostic));
}

void emit_worker_diagnostics(runtime::RunContext& context, const compiler::PlanNode& node,
                             const std::vector<diagnostics::Diagnostic>& diagnostics) {
    for (auto diagnostic : diagnostics) {
        if (diagnostic.run_id.empty()) diagnostic.run_id = context.run_id();
        if (diagnostic.node_id.empty()) diagnostic.node_id = node.node_id;
        context.diagnostic_sink().emit(std::move(diagnostic));
    }
}

[[nodiscard]] std::optional<PythonWorkerSpec> spec_for_node(const PythonWorkerOptions& options,
                                                            const compiler::PlanNode& node) {
    if (auto it = options.specs_by_executor_key.find(runtime::node_executor_key(node));
        it != options.specs_by_executor_key.end())
        return it->second;
    const auto by_node = options.specs_by_node_id.find(node.node_id);
    if (by_node != options.specs_by_node_id.end()) return by_node->second;
    const auto by_manifest = options.specs_by_manifest_node_id.find(node.manifest_node_id);
    if (by_manifest != options.specs_by_manifest_node_id.end()) return by_manifest->second;
    return std::nullopt;
}

[[nodiscard]] std::vector<runtime::ExecutorKey> python_manifest_ids(
    const PythonWorkerOptions& options) {
    std::vector<runtime::ExecutorKey> ids;
    if (options.specs_by_executor_key.empty() && options.specs_by_manifest_node_id.empty())
        ids.push_back(runtime::ExecutorKey::builtin(options.default_manifest_node_id));
    for (const auto& [key, _] : options.specs_by_executor_key) ids.push_back(key);
    for (const auto& [manifest_id, _] : options.specs_by_manifest_node_id) {
        ids.push_back(runtime::ExecutorKey::builtin(manifest_id));
    }
    std::sort(ids.begin(), ids.end());
    ids.erase(std::unique(ids.begin(), ids.end()), ids.end());
    return ids;
}

[[nodiscard]] std::map<std::string, std::string> python_node_provenance_attributes(
    const PythonWorkerSpec& spec, const PythonResolvedEnvironment& resolved_environment,
    std::string_view effective_cache_identity) {
    const auto pipe = effective_pipe_contract(spec);
    std::map<std::string, std::string> attributes;
    attributes["python.protocol"] = std::string(kPythonProtocolVersion);
    attributes["python.cache_identity"] = spec.cache_identity;
    attributes["python.effective_cache_identity"] = std::string(effective_cache_identity);
    attributes["python.environment_id"] = resolved_environment.environment_id;
    attributes["python.environment_fingerprint"] = resolved_environment.fingerprint;
    attributes["python.python_executable"] = resolved_environment.python_executable.string();
    attributes["python.worker_script"] = canonical_existing_path(spec.worker_script).string();
    attributes["python.argument_count"] = std::to_string(spec.arguments.size());
    attributes["python.output_pin_id"] = spec.output_pin_id;
    attributes["python.pipe.transport"] = pipe.transport;
    attributes["python.pipe.request_stream"] = pipe.request_stream;
    attributes["python.pipe.response_stream"] = pipe.response_stream;
    attributes["python.pipe.error_stream"] = pipe.error_stream;
    attributes["python.pipe.framing"] = pipe.framing;
    attributes["python.pipe.encoding"] = pipe.encoding;
    attributes["python.pipe.stderr_policy"] = pipe.stderr_policy;
    attributes["python.pipe.protocol_version"] = pipe.protocol_version;
    attributes["python.pipe.max_message_bytes"] = std::to_string(pipe.max_message_bytes);
    attributes["python.resources.policy"] = "host-solver-grant.v1";
    attributes["python.resources.threads"] = "1";
    attributes["python.resources.memory_bytes"] = "268435456";
    attributes["python.resources.timeout_millis"] = std::to_string(spec.timeout.count());
    attributes["python.resources.max_output_bytes"] =
        std::to_string(std::min(spec.max_message_bytes, spec.max_stdout_bytes));
    return attributes;
}

[[nodiscard]] std::map<std::string, std::string> python_output_provenance_attributes(
    const std::string& pin_id, const PythonDataRef& ref) {
    std::map<std::string, std::string> attributes;
    const auto prefix = "python.output." + pin_id + ".";
    attributes[prefix + "schema_id"] = ref.schema_id;
    attributes[prefix + "type_id"] = ref.type_id;
    attributes[prefix + "contract_version"] = std::to_string(ref.contract_version);
    attributes[prefix + "encoding"] = ref.encoding;
    if (ref.encoding != "json") {
        attributes[prefix + "path"] = ref.path.string();
        attributes[prefix + "dtype"] = ref.dtype;
        attributes[prefix + "shape"] = join_u64_vector(ref.shape);
        if (!ref.sha256.empty()) attributes[prefix + "sha256"] = ref.sha256;
    }
    return attributes;
}

[[nodiscard]] std::string first_non_empty_line(std::string_view text) {
    std::size_t pos = 0;
    while (pos < text.size()) {
        const auto end = text.find('\n', pos);
        auto line = text.substr(pos, end == std::string_view::npos ? text.size() - pos : end - pos);
        if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
        if (!line.empty()) return std::string(line);
        if (end == std::string_view::npos) break;
        pos = end + 1U;
    }
    return {};
}

}  // namespace detail
using namespace detail;
PythonProcessResult PythonProcess::run(const PythonWorkerSpec& spec,
                                       const PythonWorkerRequest& request) const {
    PythonProcessResult result;
    if (request.cancellation.is_cancelled()) {
        result.status = python_error(ErrorCode::kCancelled, "Python worker cancelled before launch",
                                     "cancellation", "Start a new run to execute this worker.");
        return result;
    }
    auto status = validate_python_worker_spec(spec);
    if (!status.ok()) {
        result.status = std::move(status);
        return result;
    }
    auto resolved_environment_result = PythonEnvResolver{}.resolve_worker_environment(spec);
    if (resolved_environment_result.is_error()) {
        result.status = resolved_environment_result.status();
        return result;
    }
    auto resolved_environment = std::move(resolved_environment_result).value();

    const auto execution_deadline = std::chrono::steady_clock::now() + spec.timeout;
    const auto pipe_contract = effective_pipe_contract(spec);
    // Caller payloads cannot enlarge this allowance. A Field-Core bridge creates
    // its subordinate ModelSession from these limits, never machine defaults.
    auto granted_request = request;
    granted_request.artifact_roots.clear();
    for (const auto& root : spec.allowed_artifact_roots)
        granted_request.artifact_roots.push_back(std::filesystem::absolute(root).string());
    if (!spec.staging_root.empty())
        granted_request.artifact_roots.push_back(
            std::filesystem::absolute(spec.staging_root).string());
    granted_request.artifact_output_root = std::filesystem::absolute(spec.staging_root).string();
    granted_request.capabilities = {"embedded_file_artifacts.v1"};
    granted_request.resources = PythonResourceGrant{};
    granted_request.resources->max_output_bytes =
        std::min(spec.max_message_bytes, spec.max_stdout_bytes);
    granted_request.resources->timeout_millis = static_cast<std::uint64_t>(spec.timeout.count());
    auto request_json = python_worker_request_to_json(granted_request);
    if (request_json.is_error()) {
        result.status = request_json.status();
        return result;
    }
    if (request_json.value().size() > pipe_contract.max_message_bytes) {
        result.status = python_error(ErrorCode::kResourceExhausted,
                                     "PythonWorkerRequest exceeds max_message_bytes",
                                     "pipe_contract.max_message_bytes",
                                     "Reduce request payload size or raise max_message_bytes.");
        return result;
    }

    std::error_code ec;
    const auto working_directory =
        spec.staging_root.empty() ? std::filesystem::temp_directory_path() : spec.staging_root;
    std::filesystem::create_directories(working_directory, ec);
    if (ec || !std::filesystem::is_directory(working_directory, ec)) {
        result.status = python_error(ErrorCode::kIoError,
                                     "failed to create Python worker staging root", "staging_root",
                                     "Check staging_root permissions or choose another directory.");
        return result;
    }

    const auto stdin_payload = request_json.value() + '\n';

    process::OneShotProcessSpec process_spec;
    process_spec.executable = resolved_environment.python_executable;
    process_spec.arguments = {spec.worker_script.string()};
    process_spec.arguments.insert(process_spec.arguments.end(), spec.arguments.begin(),
                                  spec.arguments.end());
    process_spec.environment = std::move(resolved_environment.environment);
    process_spec.working_directory = working_directory;
    process_spec.deadline = execution_deadline;
    process_spec.max_stdout_bytes = spec.max_stdout_bytes;
    process_spec.max_stderr_bytes = spec.max_stderr_bytes;
    auto transported =
        process::run_one_shot_process(process_spec, stdin_payload, request.cancellation,
                                      request.worker_budget, request.budget_owner);
    result.status = std::move(transported.status);
    result.exit_code = transported.exit_code;
    result.timed_out = transported.timed_out;
    result.stdout_truncated = transported.stdout_truncated;
    result.stderr_truncated = transported.stderr_truncated;
    result.stdout_text = std::move(transported.stdout_text);
    result.stderr_text = std::move(transported.stderr_text);

    if (!result.status.ok()) return result;
    if (request.cancellation.is_cancelled()) {
        result.status = python_error(ErrorCode::kCancelled, "Python worker execution cancelled",
                                     "cancellation", "The owned process tree has been stopped.");
        return result;
    }
    if (result.timed_out) {
        result.status =
            python_error(ErrorCode::kTimeout, "Python worker process timed out", "timeout",
                         "Increase timeout or make the worker observe cancellation sooner.");
        return result;
    }
    if (result.exit_code != 0) {
        result.status = python_error(
            ErrorCode::kPluginError,
            "Python worker process exited with code " + std::to_string(result.exit_code) +
                (result.stderr_text.empty() ? std::string{} : ": " + result.stderr_text),
            "exit_code", "Inspect stderr and the Python worker contract.");
        return result;
    }
    if (result.stdout_truncated || result.stdout_text.size() > pipe_contract.max_message_bytes) {
        result.status = python_error(
            ErrorCode::kResourceExhausted, "Python worker stdout exceeds protocol limit",
            "pipe_contract.max_message_bytes",
            "Emit one compact NDJSON response or raise max_message_bytes.");
        return result;
    }

    const auto response_line = first_non_empty_line(result.stdout_text);
    if (response_line.empty()) {
        result.status = python_error(ErrorCode::kJsonSyntax, "Python worker emitted no response",
                                     "stdout", "Emit exactly one NDJSON response line to stdout.");
        return result;
    }
    auto response = python_worker_response_from_json(response_line);
    if (response.is_error()) {
        result.status = response.status();
        return result;
    }
    if (response.value().request_id != request.request_id) {
        result.status =
            python_error(ErrorCode::kInvalidArgument, "Python worker response request_id mismatch",
                         "request_id", "Echo the request_id from the request exactly.");
        return result;
    }
    result.response = std::move(response).value();
    result.status = Status::Ok();
    return result;
}

Status install_python_worker_node_executor(runtime::NodeExecutorRegistry& registry,
                                           PythonWorkerOptions options) {
    if (options.default_manifest_node_id.empty()) {
        return python_error(ErrorCode::kInvalidArgument, "default Python manifest node id is empty",
                            "default_manifest_node_id",
                            "Provide the manifest_node_id used by Python worker nodes.");
    }

    auto executor_options = std::make_shared<PythonWorkerOptions>(std::move(options));
    auto executor = [executor_options](const compiler::PlanNode& node,
                                       runtime::RunContext& context) {
        auto spec = spec_for_node(*executor_options, node);
        if (!spec.has_value()) {
            auto status = python_error(
                ErrorCode::kInvalidArgument,
                "no PythonWorkerSpec registered for Python worker node", "python_worker_spec",
                "Register a PythonWorkerSpec by node_id or manifest_node_id.");
            emit_python_diagnostic(context, node, status);
            throw std::runtime_error(status.message());
        }

        auto spec_status = validate_python_worker_spec(*spec);
        if (!spec_status.ok()) {
            emit_python_diagnostic(context, node, spec_status);
            throw std::runtime_error(spec_status.message());
        }

        auto resolved_environment = PythonEnvResolver{}.resolve_worker_environment(*spec);
        if (resolved_environment.is_error()) {
            auto status = resolved_environment.status();
            emit_python_diagnostic(context, node, status);
            throw std::runtime_error(status.message());
        }
        auto effective_cache_identity = python_worker_effective_cache_identity(*spec);
        if (effective_cache_identity.is_error()) {
            auto status = effective_cache_identity.status();
            emit_python_diagnostic(context, node, status);
            throw std::runtime_error(status.message());
        }
        context.merge_node_provenance_attributes(
            node.node_id, python_node_provenance_attributes(*spec, resolved_environment.value(),
                                                            effective_cache_identity.value()));

        const bool cache_identity_matches = node.adapter_id == spec->cache_identity ||
                                            node.adapter_id == effective_cache_identity.value();
        if (executor_options->require_cache_identity &&
            (spec->cache_identity.empty() || !cache_identity_matches)) {
            auto status = python_error(
                ErrorCode::kInvalidArgument,
                "Python worker cache_identity must match PlanNode adapter_id", "adapter_id",
                "Use python_worker_effective_cache_identity(spec) or another stable worker spec "
                "digest in PlanNode::adapter_id so Runtime cache keys change when the external "
                "worker contract changes.");
            emit_python_diagnostic(context, node, status);
            throw std::runtime_error(status.message());
        }

        const auto data_output_count = static_cast<std::size_t>(std::count_if(
            node.outputs.begin(), node.outputs.end(), [](const auto& pin) {
                return pin.kind == blueprint::PinKind::kData;
            }));
        const auto declared_output = std::find_if(
            node.outputs.begin(), node.outputs.end(), [&](const auto& pin) {
                return pin.kind == blueprint::PinKind::kData && pin.pin_id == spec->output_pin_id;
            });
        if (data_output_count == 1U && declared_output == node.outputs.end()) {
            auto status = python_error(
                ErrorCode::kInvalidArgument,
                "Python worker output_pin_id is absent from the compiled plan node",
                "output_pin_id",
                "Regenerate the plan with the output pin declared by PythonWorkerSpec.");
            emit_python_diagnostic(context, node, status);
            throw std::runtime_error(status.message());
        }

        PythonWorkerRequest request;
        request.cancellation = context.cancellation_token();
        request.worker_budget = executor_options->worker_budget;
        request.budget_owner = executor_options->budget_owner;
        auto request_identity = identity::fingerprint_value(
            "openocean.python_activation.v2",
            nlohmann::json{{"run_id", context.run_id()}, {"node_id", node.node_id}});
        if (!request_identity.ok()) throw std::runtime_error(request_identity.status().message());
        request.request_id = request_identity.value().to_hex();
        request.node_id = node.node_id;
        request.manifest_node_id = node.manifest_node_id;
        request.adapter_id = node.adapter_id;
        for (const auto& pin : node.inputs) {
            if (pin.kind != blueprint::PinKind::kData) continue;
            auto single_input_node = node;
            single_input_node.inputs = {pin};
            auto input = python_input_for_node(*executor_options, single_input_node, context);
            auto status = input.is_error() ? input.status()
                                           : validate_python_data_ref(input.value(), *spec,
                                                                      "inputs." + pin.pin_id);
            if (!status.ok()) {
                emit_python_diagnostic(context, node, status);
                throw std::runtime_error(status.message());
            }
            request.inputs.emplace(pin.pin_id, std::move(input).value());
        }
        if (node.inputs.empty() && node.plugin_id == kPythonPluginId) {
            auto input = python_input_for_node(*executor_options, node, context);
            if (input.is_error()) throw std::runtime_error(input.status().message());
            request.inputs.emplace(owned(kPythonInputPinId), std::move(input).value());
        }
        if (const auto parameters = context.fixed_node_payload(node.node_id)) {
            request.parameters = io::parse_json_or_throw(payload_to_string(*parameters));
        } else if (const auto found =
                       executor_options->default_inputs_by_node_id.find(node.node_id);
                   found != executor_options->default_inputs_by_node_id.end()) {
            request.parameters = io::parse_json_or_throw(payload_to_string(found->second));
        }
        for (const auto& pin : node.outputs) {
            if (pin.kind != blueprint::PinKind::kData) continue;
            PythonDataRef ref;
            ref.schema_id = pin.schema_id;
            ref.type_id = pin.type_id;
            ref.contract_version = pin.contract_version;
            request.output_contracts.emplace(pin.pin_id, std::move(ref));
        }

        // Invocation ownership is independent of local node ids, including
        // repeated calls to the same nested callable and concurrent runs.
        resource::ScopedTempDir invocation("python-activation-", spec->staging_root);
        spec->staging_root = invocation.path();
        spec->allowed_artifact_roots.push_back(spec->staging_root);
        PythonProcess process;
        auto result = process.run(*spec, request);
        if (!result.ok()) {
            emit_python_diagnostic(context, node, result.status);
            throw std::runtime_error(result.status.message());
        }
        if (!result.response.ok) {
            if (!result.response.diagnostics.empty()) {
                emit_worker_diagnostics(context, node, result.response.diagnostics);
            } else {
                auto status =
                    python_error(ErrorCode::kPluginError, "Python worker returned ok=false",
                                 "response.ok", "Inspect worker diagnostics and implementation.");
                emit_python_diagnostic(context, node, status);
            }
            throw std::runtime_error("Python worker returned ok=false");
        }
        if (result.response.outputs.size() != request.output_contracts.size()) {
            auto status =
                python_error(ErrorCode::kPinTypeMismatch,
                             "Python worker output set differs from the compiled contract",
                             "outputs", "Emit exactly the declared output pins.");
            emit_python_diagnostic(context, node, status);
            throw std::runtime_error(status.message());
        }
        std::vector<std::pair<const compiler::PlanPinContract*, DataPayload>> pending;
        bool has_file_result = false;
        for (const auto& output_pin : node.outputs) {
            if (output_pin.kind != blueprint::PinKind::kData) continue;
            const auto* output = &output_pin;
            const auto& output_id = output_pin.pin_id;
            const auto output_it = result.response.outputs.find(output_id);
            if (output_it == result.response.outputs.end()) {
                auto status = python_error(ErrorCode::kInvalidArgument,
                                           "Python worker response missing declared output pin",
                                           "outputs." + output_id,
                                           "Emit a DataRef for the declared output pin.");
                emit_python_diagnostic(context, node, status);
                throw std::runtime_error(status.message());
            }
            auto output_status =
                validate_python_data_ref(output_it->second, *spec, "outputs." + output_id);
            if (!output_status.ok()) {
                emit_python_diagnostic(context, node, output_status);
                throw std::runtime_error(output_status.message());
            }
            if (output_it->second.schema_id != output->schema_id ||
                output_it->second.type_id != output->type_id ||
                output_it->second.contract_version != output->contract_version) {
                auto status = python_error(
                    ErrorCode::kPinTypeMismatch,
                    "Python worker output contract does not match plan output pin",
                    "outputs." + output_id,
                    "Emit schema_id, type_id, and contract_version matching the compiled plan.");
                emit_python_diagnostic(context, node, status);
                throw std::runtime_error(status.message());
            }

            auto runtime_payload = runtime_payload_for_data_ref(
                output_it->second, *spec, node, output_id, effective_cache_identity.value(),
                "outputs." + output_id);
            if (runtime_payload.is_error()) {
                auto status = runtime_payload.status();
                emit_python_diagnostic(context, node, status);
                throw std::runtime_error(status.message());
            }
            context.merge_node_provenance_attributes(
                node.node_id, python_output_provenance_attributes(output_id, output_it->second));
            pending.emplace_back(output, std::move(runtime_payload).value());
            has_file_result = has_file_result || output_it->second.encoding != "json";
            if (output_it->second.encoding == "json") {
                auto embedded = validate_embedded_artifacts(output_it->second.payload, *spec,
                                                            256U * 1024U * 1024U);
                if (!embedded.ok()) throw std::runtime_error(embedded.status().message());
                has_file_result = has_file_result || embedded.value();
            }
        }
        // Validate and stage every result before publishing any port. The parent
        // activation engine owns the final frame commit and cancellation check.
        for (auto& [pin, payload] : pending) {
            context.put_data(node.node_id, pin->pin_id, pin->schema_id, pin->type_id,
                             std::move(payload));
        }
        if (has_file_result) {
            // Successful file products become persistent run artifacts. Inline
            // results and every failed invocation release their staging lease.
            context.merge_node_provenance_attributes(node.node_id,
                                                     {{"python.artifact_root", invocation.path()}});
            (void)invocation.release();
        }
    };

    for (const auto& manifest_id : python_manifest_ids(*executor_options)) {
        if (!registry.register_executor(manifest_id, executor, concurrency::TaskKind::kIoBound)) {
            return python_error(ErrorCode::kInvalidArgument,
                                "Python executor manifest_node_id is already registered",
                                "manifest_node_id",
                                "Use a unique Python manifest_node_id per registry.");
        }
    }
    return Status::Ok();
}

}  // namespace openocean::python
