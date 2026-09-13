#include "openocean/artifact/artifact_transport.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <system_error>
#include <utility>

namespace openocean::artifact {

namespace {

[[nodiscard]] Status artifact_error(ErrorCode code,
                                    std::string message,
                                    std::string field_path,
                                    std::string suggestion) {
    return Status::Error(code,
                         std::move(message),
                         "artifact",
                         {},
                         {},
                         std::move(field_path),
                         std::move(suggestion));
}

[[nodiscard]] bool contains_nul(std::string_view text) noexcept {
    return text.find('\0') != std::string_view::npos;
}

[[nodiscard]] bool path_has_parent_ref(const std::filesystem::path& path) {
    for (const auto& part : path) {
        if (part == "..") return true;
    }
    return false;
}

[[nodiscard]] bool path_has_nul(const std::filesystem::path& path) {
    return contains_nul(path.string());
}

[[nodiscard]] std::filesystem::path normalized_absolute(std::filesystem::path path) {
    std::error_code ec;
    auto absolute = std::filesystem::absolute(path, ec);
    if (ec) absolute = std::move(path);
    auto weak = std::filesystem::weakly_canonical(absolute, ec);
    if (!ec) return weak.lexically_normal();
    return absolute.lexically_normal();
}

[[nodiscard]] bool path_inside_root(const std::filesystem::path& candidate,
                                    const std::filesystem::path& root) {
    const auto normalized_candidate = normalized_absolute(candidate);
    const auto normalized_root = normalized_absolute(root);
    auto candidate_it = normalized_candidate.begin();
    auto root_it = normalized_root.begin();
    for (; root_it != normalized_root.end(); ++root_it, ++candidate_it) {
        if (candidate_it == normalized_candidate.end() || *candidate_it != *root_it) {
            return false;
        }
    }
    return true;
}

[[nodiscard]] bool text_field_contains_nul(const contracts::ArtifactRef& artifact) noexcept {
    return contains_nul(artifact.artifact_id) ||
           contains_nul(artifact.schema_id) ||
           contains_nul(artifact.schema_version) ||
           contains_nul(artifact.media_type) ||
           contains_nul(artifact.artifact_uri) ||
           contains_nul(artifact.digest) ||
           contains_nul(artifact.producer_node_id) ||
           contains_nul(artifact.producer_plugin_id) ||
           contains_nul(artifact.producer_plugin_version);
}

[[nodiscard]] Status validation_result_to_status(
    const contracts::ContractValidationResult& validation) {
    if (validation.ok()) return Status::Ok();
    const auto& diagnostic = validation.diagnostics.front();
    return artifact_error(ErrorCode::kSchemaViolation,
                          diagnostic.message,
                          diagnostic.field_path,
                          diagnostic.suggestion);
}

[[nodiscard]] Result<ArtifactTransport> transport_from_json(const nlohmann::json& j) {
    if (!j.is_object()) {
        return Result<ArtifactTransport>::Error(artifact_error(
            ErrorCode::kTypeMismatch,
            "artifact descriptor transport must be an object",
            "transport",
            "Use transport.kind/path/root_id to describe how the artifact is moved."));
    }

    ArtifactTransport transport;
    transport.kind = artifact_transport_kind_from_string(j.value("kind", ""));
    transport.root_id = j.value("root_id", "");
    transport.path = std::filesystem::path(j.value("path", ""));
    transport.content_encoding = j.value("content_encoding", "binary");
    transport.mmap_hint = j.value("mmap_hint", false);
    if (const auto it = j.find("attributes"); it != j.end()) {
        if (!it->is_object()) return Result<ArtifactTransport>::Error(artifact_error(
            ErrorCode::kTypeMismatch, "transport attributes must be an object", "transport.attributes",
            "Provide string-valued transport metadata."));
        for (auto attr = it->begin(); attr != it->end(); ++attr) {
            if (!attr.value().is_string()) return Result<ArtifactTransport>::Error(artifact_error(
                ErrorCode::kTypeMismatch, "transport attribute must be a string", "transport.attributes." + attr.key(),
                "Encode transport metadata as strings."));
            transport.attributes.emplace(attr.key(), attr.value().get<std::string>());
        }
    }
    return Result<ArtifactTransport>::Ok(std::move(transport));
}

[[nodiscard]] nlohmann::json transport_to_json(const ArtifactTransport& transport) {
    nlohmann::json j{
        {"kind", std::string(to_string(transport.kind))},
        {"root_id", transport.root_id},
        {"path", transport.path.string()},
        {"content_encoding", transport.content_encoding},
        {"mmap_hint", transport.mmap_hint},
    };
    if (!transport.attributes.empty()) j["attributes"] = transport.attributes;
    return j;
}

[[nodiscard]] std::filesystem::path candidate_path(const ArtifactDescriptor& descriptor,
                                                   const ArtifactPathPolicy& policy) {
    const auto& path = descriptor.transport.path;
    if (path.is_absolute() || policy.base_root.empty()) return path;
    return policy.base_root / path;
}

[[nodiscard]] Status validate_artifact_descriptor_shape(
    const ArtifactDescriptor& descriptor,
    bool allow_path_traversal) noexcept {
    if (descriptor.descriptor_version == 0U ||
        descriptor.descriptor_version > kArtifactDescriptorVersion) {
        return artifact_error(ErrorCode::kPluginVersionMismatch,
                              "artifact descriptor_version is unsupported",
                              "descriptor_version",
                              "Use descriptor_version=1.");
    }
    auto validation_status = validation_result_to_status(descriptor.artifact.validate());
    if (!validation_status.ok()) return validation_status;
    if (text_field_contains_nul(descriptor.artifact)) {
        return artifact_error(ErrorCode::kInvalidArgument,
                              "artifact reference contains a NUL byte",
                              "artifact",
                              "Remove embedded NUL bytes from artifact metadata.");
    }
    if (descriptor.transport.kind == ArtifactTransportKind::kUnknown) {
        return artifact_error(ErrorCode::kInvalidArgument,
                              "artifact transport kind is unsupported",
                              "transport.kind",
                              "Use file, memory_map, shared_memory, or external_uri.");
    }
    if (contains_nul(descriptor.transport.root_id) ||
        contains_nul(descriptor.transport.content_encoding)) {
        return artifact_error(ErrorCode::kInvalidArgument,
                              "artifact transport metadata contains a NUL byte",
                              "transport",
                              "Remove embedded NUL bytes from transport metadata.");
    }
    if (descriptor.transport.kind == ArtifactTransportKind::kExternalUri ||
        descriptor.transport.kind == ArtifactTransportKind::kSharedMemory) {
        return Status::Ok();
    }
    if (descriptor.transport.path.empty()) {
        return artifact_error(ErrorCode::kInvalidArgument,
                              "artifact transport path is empty",
                              "transport.path",
                              "File-backed artifact descriptors must include a path.");
    }
    if (path_has_nul(descriptor.transport.path)) {
        return artifact_error(ErrorCode::kInvalidArgument,
                              "artifact transport path contains a NUL byte",
                              "transport.path",
                              "Remove embedded NUL bytes from artifact paths.");
    }
    if (!allow_path_traversal &&
        (descriptor.transport.path.is_absolute() ||
         path_has_parent_ref(descriptor.transport.path))) {
        return artifact_error(ErrorCode::kInvalidArgument,
                              "artifact transport path escapes its root",
                              "transport.path",
                              "Use a relative artifact path under the configured artifact root.");
    }
    return Status::Ok();
}

}  // namespace

std::string_view to_string(ArtifactTransportKind kind) noexcept {
    switch (kind) {
    case ArtifactTransportKind::kFile: return "file";
    case ArtifactTransportKind::kMemoryMap: return "memory_map";
    case ArtifactTransportKind::kSharedMemory: return "shared_memory";
    case ArtifactTransportKind::kExternalUri: return "external_uri";
    case ArtifactTransportKind::kUnknown: return "unknown";
    }
    return "unknown";
}

ArtifactTransportKind artifact_transport_kind_from_string(std::string_view text) noexcept {
    if (text == "file") return ArtifactTransportKind::kFile;
    if (text == "memory_map") return ArtifactTransportKind::kMemoryMap;
    if (text == "shared_memory") return ArtifactTransportKind::kSharedMemory;
    if (text == "external_uri") return ArtifactTransportKind::kExternalUri;
    return ArtifactTransportKind::kUnknown;
}

bool ArtifactTransport::operator==(const ArtifactTransport& rhs) const noexcept {
    return kind == rhs.kind &&
           root_id == rhs.root_id &&
           path == rhs.path &&
           content_encoding == rhs.content_encoding &&
           mmap_hint == rhs.mmap_hint &&
           attributes == rhs.attributes;
}

bool ArtifactDescriptor::operator==(const ArtifactDescriptor& rhs) const noexcept {
    return descriptor_version == rhs.descriptor_version &&
           artifact == rhs.artifact &&
           transport == rhs.transport &&
           attributes == rhs.attributes;
}

bool is_artifact_descriptor_json(std::string_view json_text) noexcept try {
    const auto parsed = nlohmann::json::parse(json_text.begin(), json_text.end(), nullptr, false);
    if (parsed.is_discarded() || !parsed.is_object()) return false;
    const auto it = parsed.find("kind");
    return it != parsed.end() && it->is_string() &&
           it->get<std::string>() == kArtifactDescriptorKind;
} catch (...) {
    return false;
}

bool is_artifact_descriptor_payload(const std::vector<std::uint8_t>& payload) noexcept {
    if (payload.empty()) return false;
    return is_artifact_descriptor_json(std::string_view(
        reinterpret_cast<const char*>(payload.data()), payload.size()));
}

std::string artifact_descriptor_to_json(const ArtifactDescriptor& descriptor) {
    nlohmann::json j{
        {"kind", std::string(kArtifactDescriptorKind)},
        {"descriptor_version", descriptor.descriptor_version},
        {"artifact", nlohmann::json::parse(descriptor.artifact.to_json(), nullptr, false)},
        {"transport", transport_to_json(descriptor.transport)},
    };
    if (!descriptor.attributes.empty()) j["attributes"] = descriptor.attributes;
    return j.dump();
}

Result<ArtifactDescriptor> artifact_descriptor_from_json(std::string_view json_text) try {
    const auto parsed = nlohmann::json::parse(json_text.begin(), json_text.end(), nullptr, false);
    if (parsed.is_discarded() || !parsed.is_object()) {
        return Result<ArtifactDescriptor>::Error(artifact_error(
            ErrorCode::kJsonSyntax,
            "artifact descriptor JSON is malformed",
            "artifact_descriptor",
            "Provide a JSON object with kind, descriptor_version, artifact, and transport."));
    }
    if (parsed.value("kind", "") != kArtifactDescriptorKind) {
        return Result<ArtifactDescriptor>::Error(artifact_error(
            ErrorCode::kTypeMismatch,
            "artifact descriptor kind is unsupported",
            "kind",
            "Use kind=openocean.artifact_descriptor."));
    }

    const auto version = parsed.find("descriptor_version");
    if (version != parsed.end() && !version->is_number_unsigned()) {
        return Result<ArtifactDescriptor>::Error(artifact_error(ErrorCode::kTypeMismatch,
            "artifact descriptor_version must be an unsigned integer", "descriptor_version",
            "Use the exact supported integer descriptor version."));
    }
    ArtifactDescriptor descriptor;
    const auto version_number = version == parsed.end() ? 0 : version->get<std::uint64_t>();
    if (version_number > kArtifactDescriptorVersion) {
        return Result<ArtifactDescriptor>::Error(artifact_error(ErrorCode::kPluginVersionMismatch,
            "artifact descriptor_version is unsupported", "descriptor_version",
            "Use a descriptor version supported by this runtime."));
    }
    descriptor.descriptor_version = static_cast<std::uint32_t>(version_number);
    if (descriptor.descriptor_version == 0U) {
        return Result<ArtifactDescriptor>::Error(artifact_error(
            ErrorCode::kInvalidArgument,
            "artifact descriptor_version must be greater than zero",
            "descriptor_version",
            "Use descriptor_version=1 for the current M15 artifact descriptor."));
    }
    if (descriptor.descriptor_version > kArtifactDescriptorVersion) {
        return Result<ArtifactDescriptor>::Error(artifact_error(
            ErrorCode::kPluginVersionMismatch,
            "artifact descriptor_version is newer than this runtime supports",
            "descriptor_version",
            "Regenerate the descriptor with the current OpenOcean SDK."));
    }

    const auto artifact_it = parsed.find("artifact");
    if (artifact_it == parsed.end() || !artifact_it->is_object()) {
        return Result<ArtifactDescriptor>::Error(artifact_error(
            ErrorCode::kFieldMissing,
            "artifact descriptor is missing artifact object",
            "artifact",
            "Embed the framework ArtifactRef under artifact."));
    }
    auto artifact_result = contracts::ArtifactRef::from_json(artifact_it->dump());
    if (artifact_result.is_error()) return Result<ArtifactDescriptor>::Error(artifact_result.status());
    descriptor.artifact = std::move(artifact_result).value();

    const auto transport_it = parsed.find("transport");
    if (transport_it == parsed.end()) {
        return Result<ArtifactDescriptor>::Error(artifact_error(
            ErrorCode::kFieldMissing,
            "artifact descriptor is missing transport object",
            "transport",
            "Declare file, memory_map, or external_uri transport details."));
    }
    auto transport_result = transport_from_json(*transport_it);
    if (transport_result.is_error()) return Result<ArtifactDescriptor>::Error(transport_result.status());
    descriptor.transport = std::move(transport_result).value();

    if (const auto it = parsed.find("attributes"); it != parsed.end()) {
        if (!it->is_object()) return Result<ArtifactDescriptor>::Error(artifact_error(
            ErrorCode::kTypeMismatch, "artifact attributes must be an object", "attributes",
            "Provide string-valued artifact metadata."));
        for (auto attr = it->begin(); attr != it->end(); ++attr) {
            if (!attr.value().is_string()) return Result<ArtifactDescriptor>::Error(artifact_error(
                ErrorCode::kTypeMismatch, "artifact attribute must be a string", "attributes." + attr.key(),
                "Encode artifact metadata as strings."));
            descriptor.attributes.emplace(attr.key(), attr.value().get<std::string>());
        }
    }

    auto status = validate_artifact_descriptor(descriptor);
    if (!status.ok()) return Result<ArtifactDescriptor>::Error(std::move(status));
    return Result<ArtifactDescriptor>::Ok(std::move(descriptor));
} catch (const nlohmann::json::exception& error) {
    return Result<ArtifactDescriptor>::Error(artifact_error(ErrorCode::kTypeMismatch,
        error.what(), "artifact_descriptor", "Use the declared JSON types for every descriptor field."));
}

Result<ArtifactDescriptor> artifact_descriptor_from_payload(
    const std::vector<std::uint8_t>& payload) {
    if (payload.empty()) {
        return Result<ArtifactDescriptor>::Error(artifact_error(
            ErrorCode::kInvalidArgument,
            "artifact descriptor payload is empty",
            "payload",
            "Publish a UTF-8 JSON artifact descriptor payload."));
    }
    return artifact_descriptor_from_json(std::string_view(
        reinterpret_cast<const char*>(payload.data()), payload.size()));
}

Status validate_artifact_descriptor(const ArtifactDescriptor& descriptor,
                                    const ArtifactPathPolicy& policy) {
    auto shape_status = validate_artifact_descriptor_shape(descriptor,
                                                           policy.allow_path_traversal);
    if (!shape_status.ok()) return shape_status;
    if (policy.allowed_roots.empty() && policy.base_root.empty() &&
        !policy.require_existing_file && !policy.require_size_match) {
        return Status::Ok();
    }
    auto resolved = resolve_artifact_descriptor(descriptor, policy);
    if (resolved.is_error()) return resolved.status();
    return Status::Ok();
}

Result<ResolvedArtifactDescriptor> resolve_artifact_descriptor(
    const ArtifactDescriptor& descriptor,
    const ArtifactPathPolicy& policy) {
    auto status = validate_artifact_descriptor_shape(descriptor,
                                                     policy.allow_path_traversal);
    if (!status.ok()) return Result<ResolvedArtifactDescriptor>::Error(std::move(status));

    ResolvedArtifactDescriptor resolved;
    resolved.descriptor = descriptor;
    if (descriptor.transport.kind == ArtifactTransportKind::kExternalUri ||
        descriptor.transport.kind == ArtifactTransportKind::kSharedMemory) {
        return Result<ResolvedArtifactDescriptor>::Ok(std::move(resolved));
    }

    const auto candidate = candidate_path(descriptor, policy);
    std::vector<std::filesystem::path> roots = policy.allowed_roots;
    if (!policy.base_root.empty()) roots.push_back(policy.base_root);
    if (!roots.empty()) {
        const bool allowed = std::any_of(roots.begin(), roots.end(), [&](const auto& root) {
            return path_inside_root(candidate, root);
        });
        if (!allowed) {
            return Result<ResolvedArtifactDescriptor>::Error(artifact_error(
                ErrorCode::kInvalidArgument,
                "artifact transport path is outside allowed roots",
                "transport.path",
                "Place artifacts under base_root or an allowed artifact root."));
        }
    }

    resolved.resolved_path = normalized_absolute(candidate);
    std::error_code ec;
    if (policy.require_existing_file) {
        if (!std::filesystem::exists(resolved.resolved_path, ec) ||
            !std::filesystem::is_regular_file(resolved.resolved_path, ec)) {
            return Result<ResolvedArtifactDescriptor>::Error(artifact_error(
                ErrorCode::kFileNotFound,
                "artifact transport file does not exist",
                "transport.path",
                "Write the artifact file before publishing its descriptor."));
        }
        resolved.local_path_checked = true;
    }
    if (policy.require_size_match) {
        const auto actual_size = std::filesystem::file_size(resolved.resolved_path, ec);
        if (ec) {
            return Result<ResolvedArtifactDescriptor>::Error(artifact_error(
                ErrorCode::kIoError,
                "artifact transport file size cannot be read",
                "transport.path",
                "Check artifact file permissions and retry."));
        }
        if (actual_size != descriptor.artifact.size_bytes) {
            return Result<ResolvedArtifactDescriptor>::Error(artifact_error(
                ErrorCode::kInvalidArgument,
                "artifact transport file size does not match descriptor",
                "artifact.size_bytes",
                "Update the descriptor size_bytes after writing the artifact."));
        }
        resolved.local_path_checked = true;
    }
    return Result<ResolvedArtifactDescriptor>::Ok(std::move(resolved));
}

std::map<std::string, std::string> artifact_snapshot_attributes(
    const ArtifactDescriptor& descriptor,
    std::string_view prefix) {
    const std::string p(prefix);
    std::map<std::string, std::string> attrs;
    attrs[p + ".descriptor_version"] = std::to_string(descriptor.descriptor_version);
    attrs[p + ".artifact_id"] = descriptor.artifact.artifact_id;
    attrs[p + ".schema_id"] = descriptor.artifact.schema_id;
    attrs[p + ".schema_version"] = descriptor.artifact.schema_version;
    attrs[p + ".media_type"] = descriptor.artifact.media_type;
    attrs[p + ".artifact_uri"] = descriptor.artifact.artifact_uri;
    attrs[p + ".digest"] = descriptor.artifact.digest;
    attrs[p + ".size_bytes"] = std::to_string(descriptor.artifact.size_bytes);
    attrs[p + ".producer_node_id"] = descriptor.artifact.producer_node_id;
    attrs[p + ".producer_plugin_id"] = descriptor.artifact.producer_plugin_id;
    attrs[p + ".producer_plugin_version"] = descriptor.artifact.producer_plugin_version;
    attrs[p + ".transport.kind"] = std::string(to_string(descriptor.transport.kind));
    attrs[p + ".transport.root_id"] = descriptor.transport.root_id;
    attrs[p + ".transport.content_encoding"] = descriptor.transport.content_encoding;
    attrs[p + ".transport.mmap_hint"] = descriptor.transport.mmap_hint ? "true" : "false";
    return attrs;
}

void feed_artifact_cache_facts(cache::FingerprintBuilder& builder,
                               std::string_view prefix,
                               const ArtifactDescriptor& descriptor) {
    const std::string p(prefix);
    builder.feed_param(p + ".kind", "artifact_descriptor");
    builder.feed_param(p + ".descriptor_version",
                       static_cast<std::int64_t>(descriptor.descriptor_version));
    builder.feed_param(p + ".transport_kind", std::string(to_string(descriptor.transport.kind)));
    builder.feed_param(p + ".schema_id", descriptor.artifact.schema_id);
    builder.feed_param(p + ".schema_version", descriptor.artifact.schema_version);
    builder.feed_param(p + ".media_type", descriptor.artifact.media_type);
    builder.feed_param(p + ".digest", descriptor.artifact.digest);
    builder.feed_param(p + ".size_bytes",
                       static_cast<std::int64_t>(descriptor.artifact.size_bytes));
}

Result<cache::Fingerprint> artifact_semantic_fingerprint(
    const ArtifactDescriptor& descriptor) {
    auto status = validate_artifact_descriptor(descriptor);
    if (!status.ok()) return Result<cache::Fingerprint>::Error(std::move(status));
    cache::FingerprintBuilder builder;
    feed_artifact_cache_facts(builder, "artifact", descriptor);
    return builder.finalize_checked();
}

}  // namespace openocean::artifact
