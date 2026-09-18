#pragma once
/// @file artifact_transport.hpp
/// @brief M15 artifact descriptor transport and lineage helpers.

#include <cstdint>
#include <filesystem>
#include <map>
#include <string>
#include <string_view>
#include <vector>

#include "openocean/base/result.hpp"
#include "openocean/base/status.hpp"
#include "openocean/cache/fingerprint.hpp"
#include "openocean/contracts/artifact_ref.hpp"

namespace openocean::artifact {

using contracts::kArtifactDescriptorKind;
using contracts::kArtifactDescriptorVersion;
inline constexpr std::string_view kArtifactDescriptorContentType =
    "application/vnd.openocean.artifact-descriptor+json";

enum class ArtifactTransportKind : std::uint8_t {
    kUnknown = 0,
    kFile,
    kMemoryMap,
    kSharedMemory,
    kExternalUri,
};

[[nodiscard]] std::string_view to_string(ArtifactTransportKind kind) noexcept;
[[nodiscard]] ArtifactTransportKind artifact_transport_kind_from_string(
    std::string_view text) noexcept;

struct ArtifactTransport {
    ArtifactTransportKind kind = ArtifactTransportKind::kFile;
    std::string root_id;
    std::filesystem::path path;
    std::string content_encoding = "binary";
    bool mmap_hint = false;
    std::map<std::string, std::string> attributes;

    [[nodiscard]] bool operator==(const ArtifactTransport& rhs) const noexcept;
    [[nodiscard]] bool operator!=(const ArtifactTransport& rhs) const noexcept {
        return !(*this == rhs);
    }
};

struct ArtifactDescriptor {
    std::uint32_t descriptor_version = kArtifactDescriptorVersion;
    contracts::ArtifactRef artifact;
    ArtifactTransport transport;
    std::map<std::string, std::string> attributes;

    [[nodiscard]] bool operator==(const ArtifactDescriptor& rhs) const noexcept;
    [[nodiscard]] bool operator!=(const ArtifactDescriptor& rhs) const noexcept {
        return !(*this == rhs);
    }
};

struct ArtifactPathPolicy {
    std::filesystem::path base_root;
    std::vector<std::filesystem::path> allowed_roots;
    bool allow_path_traversal = false;
    bool require_existing_file = false;
    bool require_size_match = false;
};

struct ResolvedArtifactDescriptor {
    ArtifactDescriptor descriptor;
    std::filesystem::path resolved_path;
    bool local_path_checked = false;
};

[[nodiscard]] bool is_artifact_descriptor_json(std::string_view json_text) noexcept;
[[nodiscard]] bool is_artifact_descriptor_payload(
    const std::vector<std::uint8_t>& payload) noexcept;

[[nodiscard]] nlohmann::json artifact_descriptor_to_json_object(
    const ArtifactDescriptor& descriptor);
[[nodiscard]] Result<ArtifactDescriptor> artifact_descriptor_from_json_object(
    const nlohmann::json& value);
[[nodiscard]] std::string artifact_descriptor_to_json(const ArtifactDescriptor& descriptor);
// Malformed authoring/wire fields return structured errors; allocation failures
// may propagate to the owning execution boundary rather than calling terminate.
[[nodiscard]] Result<ArtifactDescriptor> artifact_descriptor_from_json(std::string_view json_text);
[[nodiscard]] Result<ArtifactDescriptor> artifact_descriptor_from_payload(
    const std::vector<std::uint8_t>& payload);

[[nodiscard]] Status validate_artifact_descriptor(const ArtifactDescriptor& descriptor,
                                                  const ArtifactPathPolicy& policy = {});

[[nodiscard]] Result<ResolvedArtifactDescriptor> resolve_artifact_descriptor(
    const ArtifactDescriptor& descriptor, const ArtifactPathPolicy& policy);

[[nodiscard]] std::map<std::string, std::string> artifact_snapshot_attributes(
    const ArtifactDescriptor& descriptor, std::string_view prefix);

void feed_artifact_cache_facts(cache::FingerprintBuilder& builder, std::string_view prefix,
                               const ArtifactDescriptor& descriptor);

[[nodiscard]] Result<cache::Fingerprint> artifact_semantic_fingerprint(
    const ArtifactDescriptor& descriptor);

}  // namespace openocean::artifact
