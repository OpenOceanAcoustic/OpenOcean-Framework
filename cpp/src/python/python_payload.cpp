#include "python_payload.hpp"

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

#include "openocean/artifact/artifact_transport.hpp"
#include "openocean/hashing/hash_builder.hpp"
#include "openocean/python/python_worker.hpp"
#include "python_environment.hpp"
#include "python_support.hpp"
namespace openocean::python {
namespace detail {
[[nodiscard]] Result<PythonDataRef> python_input_for_node(const PythonWorkerOptions& options,
                                                          const compiler::PlanNode& node,
                                                          runtime::RunContext& context) {
    const auto default_it = options.default_inputs_by_node_id.find(node.node_id);
    const auto default_payload = default_it == options.default_inputs_by_node_id.end()
                                     ? options.default_input_payload
                                     : default_it->second;

    auto make_ref = [](const compiler::PlanPinContract& pin, DataPayload payload) {
        PythonDataRef ref;
        ref.schema_id = pin.schema_id.empty() ? owned(kPythonJsonSchemaId) : pin.schema_id;
        ref.type_id = pin.type_id.empty() ? owned(kPythonJsonTypeId) : pin.type_id;
        ref.contract_version = pin.contract_version == 0U ? 1U : pin.contract_version;
        ref.encoding = "json";
        ref.payload = std::move(payload);
        return ref;
    };

    if (node.inputs.empty()) {
        compiler::PlanPinContract pin;
        pin.pin_id = owned(kPythonInputPinId);
        pin.schema_id = owned(kPythonJsonSchemaId);
        pin.type_id = owned(kPythonJsonTypeId);
        pin.contract_version = 1;
        return Result<PythonDataRef>::Ok(make_ref(pin, default_payload));
    }
    if (node.inputs.size() != 1U) {
        return Result<PythonDataRef>::Error(python_error(
            ErrorCode::kInvalidArgument,
            "Python worker node supports exactly one input pin in this slice", "inputs",
            "Use one canonical JSON input payload for the M09 first Python Worker slice."));
    }

    const auto& input = node.inputs.front();
    if (context.has_data(node.node_id, input.pin_id, input.schema_id, input.type_id)) {
        return Result<PythonDataRef>::Ok(make_ref(
            input, context.get_data(node.node_id, input.pin_id, input.schema_id, input.type_id)));
    }
    const auto bindings = context.data_input_bindings(node.node_id);
    const auto binding_it =
        std::find_if(bindings.begin(), bindings.end(),
                     [&](const auto& binding) { return binding.target_pin_id == input.pin_id; });
    if (binding_it == bindings.end()) {
        return Result<PythonDataRef>::Error(python_error(
            ErrorCode::kMissingDependency, "Python worker input has no upstream data binding",
            "edges", "Connect the Python input pin or provide a default worker input."));
    }
    if (!context.has_data(binding_it->source_node_id, binding_it->source_pin_id,
                          binding_it->schema_id, binding_it->source_type_id)) {
        return Result<PythonDataRef>::Error(
            python_error(ErrorCode::kMissingDependency, "Python worker upstream payload is missing",
                         "data", "Ensure the upstream node writes the Python input payload."));
    }
    return Result<PythonDataRef>::Ok(
        make_ref(input, context.get_data(binding_it->source_node_id, binding_it->source_pin_id,
                                         binding_it->schema_id, binding_it->source_type_id)));
}

[[nodiscard]] std::filesystem::path python_artifact_candidate_path(const PythonWorkerSpec& spec,
                                                                   const PythonDataRef& ref) {
    return ref.path.is_absolute() ? ref.path : spec.staging_root / ref.path;
}

[[nodiscard]] Result<std::uint64_t> python_artifact_file_size(const std::filesystem::path& path,
                                                              std::string_view field_path) {
    std::error_code ec;
    const auto size = std::filesystem::file_size(path, ec);
    if (ec) {
        return Result<std::uint64_t>::Error(
            python_error(ErrorCode::kIoError, "Python artifact file size cannot be read",
                         owned(field_path) + ".path",
                         "Check artifact file permissions before publishing the descriptor."));
    }
    return Result<std::uint64_t>::Ok(static_cast<std::uint64_t>(size));
}

[[nodiscard]] Result<std::string> python_artifact_file_digest(const std::filesystem::path& path,
                                                              std::string_view field_path) {
    std::ifstream input(path, std::ios::binary);
    if (!input) {
        return Result<std::string>::Error(python_error(
            ErrorCode::kFileNotFound, "Python artifact file cannot be opened for digest",
            owned(field_path) + ".path",
            "Write the artifact file before publishing the descriptor."));
    }

    hashing::HashBuilder builder;
    std::array<char, std::size_t{64U} * 1024U> buffer{};
    while (input) {
        input.read(buffer.data(), static_cast<std::streamsize>(buffer.size()));
        const auto read_count = input.gcount();
        if (read_count > 0) {
            builder.update(buffer.data(), static_cast<std::size_t>(read_count));
        }
    }
    if (input.bad()) {
        return Result<std::string>::Error(python_error(
            ErrorCode::kIoError, "Python artifact file cannot be read for digest",
            owned(field_path) + ".path", "Check artifact file permissions and retry."));
    }
    return Result<std::string>::Ok("openocean-fp256:" + builder.finalize().to_hex());
}

[[nodiscard]] std::string python_artifact_digest_text(const PythonDataRef& ref) {
    if (ref.sha256.empty()) return {};
    if (ref.sha256.rfind("sha256:", 0U) == 0U) return ref.sha256;
    return "sha256:" + ref.sha256;
}

[[nodiscard]] std::string python_artifact_media_type(const PythonDataRef& ref) {
    if (ref.encoding == "npy_file") return "application/x-npy";
    if (ref.encoding == "file_ref") return "application/octet-stream";
    return "application/octet-stream";
}

[[nodiscard]] Result<artifact::ArtifactDescriptor> python_artifact_descriptor_for_data_ref(
    const PythonDataRef& ref, const PythonWorkerSpec& spec, const compiler::PlanNode& node,
    std::string_view output_pin_id, std::string_view effective_cache_identity,
    std::string_view field_path) {
    const auto artifact_path = python_artifact_candidate_path(spec, ref);
    auto size = python_artifact_file_size(artifact_path, field_path);
    if (size.is_error()) return Result<artifact::ArtifactDescriptor>::Error(size.status());

    auto digest = python_artifact_digest_text(ref);
    if (digest.empty()) {
        auto computed = python_artifact_file_digest(artifact_path, field_path);
        if (computed.is_error()) {
            return Result<artifact::ArtifactDescriptor>::Error(computed.status());
        }
        digest = std::move(computed).value();
    }

    artifact::ArtifactDescriptor descriptor;
    descriptor.artifact.artifact_id = node.node_id + "." + owned(output_pin_id);
    descriptor.artifact.schema_id = ref.schema_id;
    descriptor.artifact.schema_version = std::to_string(ref.contract_version);
    descriptor.artifact.media_type = python_artifact_media_type(ref);
    descriptor.artifact.artifact_uri =
        "artifact://python/" + node.node_id + "/" + owned(output_pin_id);
    descriptor.artifact.digest = std::move(digest);
    descriptor.artifact.size_bytes = size.value();
    descriptor.artifact.producer_node_id = node.node_id;
    descriptor.artifact.producer_plugin_id =
        node.plugin_id.empty() ? owned(kPythonPluginId) : node.plugin_id;
    descriptor.artifact.producer_plugin_version = owned(effective_cache_identity);

    descriptor.transport.kind = artifact::ArtifactTransportKind::kFile;
    descriptor.transport.root_id = "python.staging_root";
    descriptor.transport.path = ref.path;
    // Root remains explicit provenance, not a request to bypass path policy.
    // Readers must first authorize it under their host-issued artifact roots.
    descriptor.transport.attributes["base_root"] = spec.staging_root.string();
    descriptor.transport.content_encoding = ref.encoding;
    descriptor.transport.mmap_hint = ref.encoding == "npy_file";
    descriptor.transport.attributes["dtype"] = ref.dtype;
    descriptor.transport.attributes["shape"] = join_u64_vector(ref.shape);
    if (!ref.sha256.empty()) descriptor.transport.attributes["sha256"] = ref.sha256;

    descriptor.attributes["python.type_id"] = ref.type_id;
    descriptor.attributes["python.contract_version"] = std::to_string(ref.contract_version);

    artifact::ArtifactPathPolicy policy;
    policy.base_root = spec.staging_root;
    policy.allowed_roots = spec.allowed_artifact_roots;
    policy.allow_path_traversal = spec.allow_path_traversal;
    policy.require_existing_file = true;
    policy.require_size_match = true;
    auto status = artifact::validate_artifact_descriptor(descriptor, policy);
    if (!status.ok()) return Result<artifact::ArtifactDescriptor>::Error(std::move(status));

    return Result<artifact::ArtifactDescriptor>::Ok(std::move(descriptor));
}

[[nodiscard]] Result<DataPayload> runtime_payload_for_data_ref(
    const PythonDataRef& ref, const PythonWorkerSpec& spec, const compiler::PlanNode& node,
    std::string_view output_pin_id, std::string_view effective_cache_identity,
    std::string_view field_path) {
    if (ref.encoding == "json") {
        return Result<DataPayload>::Ok(ref.payload);
    }

    auto descriptor = python_artifact_descriptor_for_data_ref(ref, spec, node, output_pin_id,
                                                              effective_cache_identity, field_path);
    if (descriptor.is_error()) return Result<DataPayload>::Error(descriptor.status());
    return Result<DataPayload>::Ok(
        string_to_payload(artifact::artifact_descriptor_to_json(descriptor.value())));
}

}  // namespace detail
using namespace detail;

}  // namespace openocean::python
