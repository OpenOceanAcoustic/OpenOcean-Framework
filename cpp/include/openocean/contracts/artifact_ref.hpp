#pragma once

#include <cstdint>
#include <map>
#include <nlohmann/json.hpp>
#include <string>
#include <string_view>
#include <vector>

#include "contract_validation.hpp"
#include "openocean/base/result.hpp"

namespace openocean::contracts {

// Wire identities live in Contracts; transport implementations reuse these names.
inline constexpr std::string_view kArtifactDescriptorKind = "openocean.artifact_descriptor";
inline constexpr std::uint32_t kArtifactDescriptorVersion = 1;
inline constexpr std::string_view kArtifactTransportFile = "file";
inline constexpr std::string_view kArtifactTransportMemoryMap = "memory_map";
inline constexpr std::string_view kArtifactTransportSharedMemory = "shared_memory";
inline constexpr std::string_view kArtifactTransportExternalUri = "external_uri";

struct ArtifactRef {
    std::string artifact_id;
    std::string schema_id;
    std::string schema_version;
    std::string media_type;
    std::string artifact_uri;
    std::string digest;
    std::uint64_t size_bytes = 0;
    std::string producer_node_id;
    std::string producer_plugin_id;
    std::string producer_plugin_version;

    [[nodiscard]] ContractValidationResult validate() const;
    [[nodiscard]] std::string to_json() const;
    [[nodiscard]] nlohmann::json to_json_object() const;
    [[nodiscard]] static Result<ArtifactRef> from_json_object(const nlohmann::json& value);
    [[nodiscard]] static Result<ArtifactRef> from_json(std::string_view json_text);

    [[nodiscard]] bool operator==(const ArtifactRef& rhs) const noexcept;
    [[nodiscard]] bool operator!=(const ArtifactRef& rhs) const noexcept { return !(*this == rhs); }
};

enum class AuditStatus {
    kUnknown = 0,
    kPassed,
    kFailed,
    kUnavailable,
};

[[nodiscard]] std::string_view to_string(AuditStatus status) noexcept;
[[nodiscard]] AuditStatus audit_status_from_string(std::string_view text) noexcept;

struct AuditReport {
    ArtifactRef artifact;
    AuditStatus trace_status = AuditStatus::kUnknown;
    AuditStatus semantic_status = AuditStatus::kUnknown;
    std::vector<diagnostics::Diagnostic> diagnostics;

    [[nodiscard]] static AuditReport trace_passed(ArtifactRef artifact);
    [[nodiscard]] std::map<std::string, std::string> to_snapshot_attributes(
        std::string_view prefix) const;
    [[nodiscard]] std::string to_json() const;
    [[nodiscard]] nlohmann::json to_json_object() const;
    [[nodiscard]] static Result<AuditReport> from_json_object(const nlohmann::json& value);
    [[nodiscard]] static Result<AuditReport> from_json(std::string_view json_text);

    [[nodiscard]] bool operator==(const AuditReport& rhs) const noexcept;
    [[nodiscard]] bool operator!=(const AuditReport& rhs) const noexcept { return !(*this == rhs); }
};

}  // namespace openocean::contracts
