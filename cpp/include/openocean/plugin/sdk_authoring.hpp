#pragma once

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

#include "openocean/contracts/contract_validation.hpp"
#include "openocean/plugin/sdk.hpp"

namespace openocean::plugin {

struct SdkAuthoringArtifact {
    GeneratedFileKind kind = GeneratedFileKind::kUnknown;
    std::filesystem::path relative_path;
    std::string role;
    std::string schema_id;
    std::string schema_version;
    std::string interface_hash;
    std::string protocol;
    std::string digest;
    bool required_for_package = false;
};

struct SdkAuthoringIndex {
    std::string plugin_id;
    std::string plugin_version;
    std::string stable_abi_version;
    std::string payload_encoding;
    std::vector<SdkAuthoringArtifact> artifacts;
    contracts::ContractValidationResult validation;

    [[nodiscard]] bool ok() const noexcept { return validation.ok(); }
};

[[nodiscard]] SdkAuthoringIndex build_sdk_authoring_index(const PluginSdkPackage& package,
                                                          const std::vector<GeneratedFile>& files);

[[nodiscard]] const SdkAuthoringArtifact* find_authoring_artifact(
    const SdkAuthoringIndex& index, std::string_view relative_path) noexcept;

}  // namespace openocean::plugin
