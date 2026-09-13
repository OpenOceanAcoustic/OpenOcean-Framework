#include "openocean/plugin/sdk.hpp"

#include "openocean/artifact/shared_artifact_store.hpp"
#include "openocean/hashing/hash_builder.hpp"
#include "openocean/process/process_pool.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cstring>
#include <exception>
#include <iostream>
#include <limits>
#include <memory>
#include <sstream>
#include <string>
#include <utility>

namespace openocean::plugin {

namespace {

using Json = nlohmann::ordered_json;

constexpr std::size_t kMaxControlLineBytes = std::size_t{1024U} * 1024U;
constexpr std::size_t kMaxDiagnostics = 64U;
constexpr std::size_t kMaxDiagnosticBytes = 4096U;

struct WorkerInvocationState {
    std::istream* input = nullptr;
    std::ostream* output = nullptr;
    std::string protocol;
    std::string request_id;
    std::string run_id;
    std::string node_id;
    std::string worker_id;
    std::string plugin_id;
    std::string plugin_version;
    std::vector<Json> diagnostics;
};

[[nodiscard]] std::shared_ptr<WorkerInvocationState> state_from(
    const std::shared_ptr<void>& state) {
    return std::static_pointer_cast<WorkerInvocationState>(state);
}

[[nodiscard]] bool contains_nul(std::string_view value) noexcept {
    return value.find('\0') != std::string_view::npos;
}

[[nodiscard]] Result<std::string> read_bounded_line(std::istream& input) {
    std::string line;
    line.reserve(4096U);
    char value = 0;
    while (input.get(value)) {
        if (value == '\n') return Result<std::string>::Ok(std::move(line));
        if (value == '\r') continue;
        if (line.size() >= kMaxControlLineBytes) {
            return Result<std::string>::Error(
                ErrorCode::kResourceExhausted,
                "process worker control line exceeds the SDK safety limit");
        }
        line.push_back(value);
    }
    if (!line.empty()) return Result<std::string>::Ok(std::move(line));
    return Result<std::string>::Error(ErrorCode::kIoError,
                                      "process worker control stream closed");
}

[[nodiscard]] Result<Json> read_control_object(std::istream& input) {
    auto line = read_bounded_line(input);
    if (line.is_error()) return Result<Json>::Error(line.status());
    auto parsed = Json::parse(line.value(), nullptr, false);
    if (parsed.is_discarded() || !parsed.is_object()) {
        return Result<Json>::Error(ErrorCode::kJsonSyntax,
                                   "process worker control response is invalid JSON");
    }
    return Result<Json>::Ok(std::move(parsed));
}

void write_control_object(std::ostream& output, const Json& value) {
    output << value.dump() << '\n';
    output.flush();
}

[[nodiscard]] Json response_base(const Json& request,
                                 std::string kind,
                                 bool ok = true) {
    return Json{{"protocol", request.value("protocol", std::string{})},
                {"kind", std::move(kind)},
                {"request_id", request.value("request_id", std::string{})},
                {"ok", ok},
                {"payload", Json::object()}};
}

[[nodiscard]] Json status_json(const Status& status) {
    return Json{{"code", std::string(to_string(status.code()))},
                {"message", status.message()},
                {"location", status.location()},
                {"field_path", status.field_path()},
                {"suggestion", status.suggestion()}};
}

void write_error(std::ostream& output,
                 const Json& request,
                 const Status& status) {
    auto response = response_base(request, "error", false);
    response["message"] = status.message();
    response["status"] = status_json(status);
    write_control_object(output, response);
}

[[nodiscard]] const contracts::PayloadSchema* find_schema(
    const PluginPackageSpec& package_spec,
    std::string_view schema_id) {
    for (const auto& payload : package_spec.plugin.export_result.payloads) {
        if (payload.schema.schema_id == schema_id) return &payload.schema;
    }
    return nullptr;
}

[[nodiscard]] Result<std::string> stable_input_json(
    const Json& payload,
    const contracts::PayloadSchema& schema) {
    if (const auto envelope_it = payload.find("envelope");
        envelope_it != payload.end() && envelope_it->is_object()) {
        auto envelope = wire::payload_envelope_from_json(envelope_it->dump());
        if (envelope.is_error()) return Result<std::string>::Error(envelope.status());
        if (envelope.value().schema_id != schema.schema_id ||
            envelope.value().schema_version != schema.schema_version ||
            envelope.value().interface_hash != wire::interface_hash_for_schema(schema)) {
            return Result<std::string>::Error(Status::Error(
                ErrorCode::kPluginVersionMismatch,
                "input PayloadEnvelope does not match the plugin request interface",
                "plugin.sdk.cpp_model_worker",
                {},
                {},
                "payload.envelope",
                "Recompile the graph against the installed plugin interface hash."));
        }
        if (!envelope.value().uses_inline_payload()) {
            return Result<std::string>::Error(Status::Error(
                ErrorCode::kNotImplemented,
                "whole-payload shared artifact envelopes are not supported by the C++ model host v1",
                "plugin.sdk.cpp_model_worker",
                {},
                {},
                "payload.envelope.transport",
                "Use inline Stable ABI metadata with ArtifactRef fields for large data."));
        }
        return wire::decode_json_payload(schema, envelope.value().inline_payload);
    }

    auto envelope = wire::make_inline_payload_envelope(
        schema, schema.schema_id, payload.dump());
    if (envelope.is_error()) return Result<std::string>::Error(envelope.status());
    return wire::decode_json_payload(schema, envelope.value().inline_payload);
}

class ScopedModelOutputCapture {
public:
    ScopedModelOutputCapture()
        : cout_buffer_(std::cout.rdbuf(capture_.rdbuf())),
          cerr_buffer_(std::cerr.rdbuf(capture_.rdbuf())) {}

    ~ScopedModelOutputCapture() {
        std::cout.rdbuf(cout_buffer_);
        std::cerr.rdbuf(cerr_buffer_);
    }

    ScopedModelOutputCapture(const ScopedModelOutputCapture&) = delete;
    ScopedModelOutputCapture& operator=(const ScopedModelOutputCapture&) = delete;

    [[nodiscard]] std::string text() const { return capture_.str(); }

private:
    std::ostringstream capture_;
    std::streambuf* cout_buffer_ = nullptr;
    std::streambuf* cerr_buffer_ = nullptr;
};

[[nodiscard]] Status validate_control_response(const Json& response,
                                               const WorkerInvocationState& state,
                                               std::string_view expected_kind) {
    if (response.value("protocol", std::string{}) != state.protocol ||
        response.value("request_id", std::string{}) != state.request_id ||
        response.value("kind", std::string{}) != expected_kind) {
        return Status::Error(ErrorCode::kPluginVersionMismatch,
                             "Framework control response identity does not match the worker request");
    }
    if (!response.value("ok", false)) {
        return Status::Error(ErrorCode::kPluginError,
                             response.value("message", "Framework rejected worker control request"));
    }
    return Status::Ok();
}

}  // namespace

const std::string& WorkerInvocationContext::run_id() const noexcept {
    static const std::string empty;
    const auto state = state_from(state_);
    return state == nullptr ? empty : state->run_id;
}

const std::string& WorkerInvocationContext::node_id() const noexcept {
    static const std::string empty;
    const auto state = state_from(state_);
    return state == nullptr ? empty : state->node_id;
}

Result<artifact::ArtifactDescriptor> WorkerInvocationContext::publish_artifact(
    const WorkerArtifactSpec& spec,
    const std::vector<std::uint8_t>& bytes) {
    const auto state = state_from(state_);
    if (state == nullptr || state->input == nullptr || state->output == nullptr) {
        return Result<artifact::ArtifactDescriptor>::Error(
            ErrorCode::kRuntimeError,
            "worker invocation context is not attached to a protocol request");
    }
    if (spec.artifact_id.empty() || spec.schema_id.empty() ||
        spec.dtype.empty() || spec.layout.empty() || bytes.empty() ||
        contains_nul(spec.artifact_id) || contains_nul(spec.schema_id)) {
        return Result<artifact::ArtifactDescriptor>::Error(
            ErrorCode::kInvalidArgument,
            "worker artifact specification is incomplete or invalid");
    }

    Json allocation = {
        {"protocol", state->protocol},
        {"kind", "alloc_request"},
        {"request_id", state->request_id},
        {"ok", true},
        {"payload", Json{{"run_id", state->run_id},
                         {"node_id", state->node_id},
                         {"artifact_id", spec.artifact_id},
                         {"schema_id", spec.schema_id},
                         {"schema_version", spec.schema_version},
                         {"media_type", spec.media_type},
                         {"producer_plugin_id", state->plugin_id},
                         {"producer_plugin_version", state->plugin_version},
                         {"bytes", bytes.size()},
                         {"shared_layout", artifact::kSharedArtifactLayoutVersion},
                         {"dtype", spec.dtype},
                         {"shape", spec.shape},
                         {"layout", spec.layout},
                         {"ephemeral", spec.ephemeral}}}};
    write_control_object(*state->output, allocation);
    auto allocation_response = read_control_object(*state->input);
    if (allocation_response.is_error()) {
        return Result<artifact::ArtifactDescriptor>::Error(
            allocation_response.status());
    }
    auto status = validate_control_response(allocation_response.value(),
                                            *state,
                                            "alloc_response");
    if (!status.ok()) return Result<artifact::ArtifactDescriptor>::Error(status);

    const auto allocation_payload =
        allocation_response.value().value("payload", Json::object());
    const auto lease_id = allocation_payload.value("lease_id", std::string{});
    const auto shared_name = allocation_payload.value("shared_name", std::string{});
    const auto allocated_bytes = allocation_payload.value("bytes", std::size_t{0});
    if (lease_id.empty() || shared_name.empty() || allocated_bytes != bytes.size() ||
        allocation_payload.value("shared_layout", "") != artifact::kSharedArtifactLayoutVersion) {
        return Result<artifact::ArtifactDescriptor>::Error(
            ErrorCode::kPluginError,
            "Framework shared artifact allocation response is incomplete");
    }

    auto mapping = artifact::map_named_shared_artifact_for_write(shared_name,
                                                                 bytes.size());
    if (mapping.is_error()) {
        return Result<artifact::ArtifactDescriptor>::Error(mapping.status());
    }
    std::memcpy(mapping.value().data(), bytes.data(), bytes.size());
    hashing::HashBuilder digest;
    digest.update(bytes.data(), bytes.size());

    Json commit = {
        {"protocol", state->protocol},
        {"kind", "artifact_commit"},
        {"request_id", state->request_id},
        {"ok", true},
        {"payload", Json{{"lease_id", lease_id},
                         {"digest", "openocean-hash256:" + digest.finalize().to_hex()},
                         {"bytes_written", bytes.size()}}}};
    write_control_object(*state->output, commit);
    auto commit_response = read_control_object(*state->input);
    if (commit_response.is_error()) {
        return Result<artifact::ArtifactDescriptor>::Error(commit_response.status());
    }
    status = validate_control_response(commit_response.value(),
                                       *state,
                                       "artifact_commit_response");
    if (!status.ok()) return Result<artifact::ArtifactDescriptor>::Error(status);
    const auto descriptor_json = commit_response.value()
        .value("payload", Json::object())
        .value("descriptor", Json::object());
    return artifact::artifact_descriptor_from_json(descriptor_json.dump());
}

Result<std::vector<std::uint8_t>> WorkerInvocationContext::read_artifact(
    const artifact::ArtifactDescriptor& descriptor,
    std::size_t max_bytes) const {
    constexpr std::string_view kVerifiedDigestPrefix = "openocean-hash256:";
    if (!artifact::is_shared_memory_descriptor(descriptor)) {
        return Result<std::vector<std::uint8_t>>::Error(
            ErrorCode::kInvalidArgument,
            "C++ model workers can only read shared_memory artifacts directly");
    }
    const auto layout_status = artifact::validate_shared_artifact_layout(descriptor);
    if (!layout_status.ok()) return Result<std::vector<std::uint8_t>>::Error(layout_status);
    const auto declared_bytes = descriptor.artifact.size_bytes;
    if (declared_bytes == 0U || declared_bytes > max_bytes ||
        declared_bytes > std::numeric_limits<std::size_t>::max()) {
        return Result<std::vector<std::uint8_t>>::Error(
            ErrorCode::kResourceExhausted,
            "shared artifact exceeds the worker read budget");
    }
    const auto name = descriptor.transport.attributes.find("name");
    if (name == descriptor.transport.attributes.end()) {
        return Result<std::vector<std::uint8_t>>::Error(
            ErrorCode::kFieldMissing,
            "shared artifact descriptor is missing its mapping name");
    }
    auto mapping = artifact::map_named_shared_artifact_for_read(
        name->second,
        static_cast<std::size_t>(declared_bytes));
    if (mapping.is_error()) {
        return Result<std::vector<std::uint8_t>>::Error(mapping.status());
    }
    std::vector<std::uint8_t> bytes(mapping.value().data(),
                                    mapping.value().data() + mapping.value().size());
    if (!descriptor.artifact.digest.starts_with(kVerifiedDigestPrefix)) {
        return Result<std::vector<std::uint8_t>>::Error(
            ErrorCode::kInvalidArgument,
            "shared artifact descriptor does not carry a verified OpenOcean digest");
    }
    hashing::HashBuilder digest;
    digest.update(bytes.data(), bytes.size());
    if (digest.finalize().to_hex() !=
        descriptor.artifact.digest.substr(kVerifiedDigestPrefix.size())) {
        return Result<std::vector<std::uint8_t>>::Error(
            ErrorCode::kInvalidArgument,
            "shared artifact bytes do not match the descriptor digest");
    }
    return Result<std::vector<std::uint8_t>>::Ok(std::move(bytes));
}

void WorkerInvocationContext::add_diagnostic(SdkLogLevel level,
                                             std::string message,
                                             std::string code) {
    const auto state = state_from(state_);
    if (state == nullptr || message.empty() ||
        state->diagnostics.size() >= kMaxDiagnostics) {
        return;
    }
    if (message.size() > kMaxDiagnosticBytes) message.resize(kMaxDiagnosticBytes);
    state->diagnostics.push_back(Json{{"severity", std::string(to_string(level))},
                                      {"code", std::move(code)},
                                      {"message", std::move(message)}});
}

int run_cpp_model_worker(const PluginPackageSpec& package_spec,
                         std::string_view input_schema_id,
                         std::string_view output_schema_id,
                         const JsonModelExecutor& executor,
                         int argc,
                         const char* const* argv) {
    (void)argc;
    (void)argv;
    const auto package_validation = validate_plugin_package_spec(package_spec);
    if (!package_validation.ok() || !executor) return 2;
    const auto* input_schema = find_schema(package_spec, input_schema_id);
    const auto* output_schema = find_schema(package_spec, output_schema_id);
    if (input_schema == nullptr || output_schema == nullptr) return 2;

    std::string request_line;
    while (std::getline(std::cin, request_line)) {
        if (request_line.size() > kMaxControlLineBytes) return 3;
        auto request = Json::parse(request_line, nullptr, false);
        if (request.is_discarded() || !request.is_object()) {
            Json malformed{{"protocol", std::string(process::kProcessWorkerProtocolV3)},
                           {"kind", "parse"},
                           {"request_id", ""},
                           {"ok", false},
                           {"message", "process worker request is invalid JSON"},
                           {"payload", Json::object()}};
            write_control_object(std::cout, malformed);
            continue;
        }
        if (request.value("protocol", std::string{}) !=
            process::kProcessWorkerProtocolV3) {
            write_error(std::cout,
                        request,
                        Status::Error(ErrorCode::kPluginVersionMismatch,
                                      "C++ model worker requires openocean.process_worker.v3"));
            continue;
        }

        const auto kind = request.value("kind", std::string{});
        if (kind == "init" || kind == "health" || kind == "reset") {
            write_control_object(std::cout, response_base(request, kind));
            continue;
        }
        if (kind == "shutdown") {
            write_control_object(std::cout, response_base(request, kind));
            return 0;
        }
        if (kind != "run") {
            write_error(std::cout,
                        request,
                        Status::Error(ErrorCode::kInvalidArgument,
                                      "C++ model worker received an unsupported command"));
            continue;
        }

        const auto payload = request.value("payload", Json::object());
        if (!payload.is_object()) {
            write_error(std::cout,
                        request,
                        Status::Error(ErrorCode::kTypeMismatch,
                                      "C++ model worker payload must be an object"));
            continue;
        }
        auto stable_json = stable_input_json(payload, *input_schema);
        if (stable_json.is_error()) {
            write_error(std::cout, request, stable_json.status());
            continue;
        }
        auto typed_json = Json::parse(stable_json.value(), nullptr, false);
        if (!typed_json.is_object()) {
            write_error(std::cout,
                        request,
                        Status::Error(ErrorCode::kParseError,
                                      "decoded Stable ABI request is not an object"));
            continue;
        }

        auto original_stdout = std::cout.rdbuf();
        std::ostream protocol_output(original_stdout);
        auto state = std::make_shared<WorkerInvocationState>();
        state->input = &std::cin;
        state->output = &protocol_output;
        state->protocol = request.value("protocol", std::string{});
        state->request_id = request.value("request_id", std::string{});
        state->run_id = request.value("run_id", std::string{});
        state->worker_id = request.value("worker_id", std::string{});
        state->node_id = request.value("node_id", state->worker_id);
        if (state->run_id.empty() || contains_nul(state->run_id)) {
            write_error(protocol_output,
                        request,
                        Status::Error(ErrorCode::kInvalidArgument,
                                      "C++ model worker requires a valid run_id"));
            continue;
        }
        state->plugin_id = package_spec.plugin.spec.plugin_id;
        state->plugin_version = package_spec.plugin.spec.version;
        WorkerInvocationContext context(state);

        Result<Json> result = Result<Json>::Error(
            ErrorCode::kUnknown,
            "C++ model executor did not return a result");
        std::string captured;
        try {
            ScopedModelOutputCapture capture;
            result = executor(typed_json, context);
            captured = capture.text();
        } catch (const std::exception& exception) {
            result = Result<Json>::Error(ErrorCode::kPluginError,
                                         std::string("C++ model executor threw: ") +
                                             exception.what());
        } catch (...) {
            result = Result<Json>::Error(ErrorCode::kPluginError,
                                         "C++ model executor threw an unknown exception");
        }
        if (!captured.empty()) {
            context.add_diagnostic(SdkLogLevel::kInfo,
                                   std::move(captured),
                                   "OO-SDK-MODEL-OUTPUT");
        }
        if (result.is_error()) {
            write_error(std::cout, request, result.status());
            continue;
        }
        if (!result.value().is_object()) {
            write_error(std::cout,
                        request,
                        Status::Error(ErrorCode::kTypeMismatch,
                                      "C++ model executor response must encode as an object"));
            continue;
        }

        auto envelope = wire::make_inline_payload_envelope(
            *output_schema,
            output_schema->schema_id,
            result.value().dump());
        if (envelope.is_error()) {
            write_error(std::cout, request, envelope.status());
            continue;
        }
        auto response_payload = std::move(result).value();
        response_payload["envelope"] = Json::parse(
            wire::payload_envelope_to_json(envelope.value()), nullptr, false);
        if (!response_payload.contains("diagnostics") ||
            !response_payload["diagnostics"].is_array()) {
            response_payload["diagnostics"] = Json::array();
        }
        for (auto& diagnostic : state->diagnostics) {
            response_payload["diagnostics"].push_back(std::move(diagnostic));
        }
        auto response = response_base(request, "run_result");
        response["payload"] = std::move(response_payload);
        write_control_object(std::cout, response);
    }
    return 0;
}

}  // namespace openocean::plugin
