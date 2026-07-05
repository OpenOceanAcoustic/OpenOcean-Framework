#pragma once

#include "openocean/artifact/artifact_transport.hpp"
#include "openocean/base/result.hpp"
#include "openocean/contracts/contract_validation.hpp"
#include "openocean/process/process_pool.hpp"
#include "openocean/wire/stable_abi.hpp"

#include <map>
#include <optional>
#include <string>
#include <vector>

namespace openocean::process {

struct PluginDataPlaneFacts {
    ProcessPoolKey worker;
    std::optional<wire::PayloadEnvelope> input_envelope;
    std::optional<wire::PayloadEnvelope> output_envelope;
    std::vector<artifact::ArtifactDescriptor> output_artifacts;
    std::map<std::string, std::string> attributes;
};

struct PluginDataPlaneMaterialization {
    std::map<std::string, std::string> snapshot_attributes;
    std::string cache_identity_fragment;
    contracts::ContractValidationResult validation;

    [[nodiscard]] bool ok() const noexcept { return validation.ok(); }
};

[[nodiscard]] PluginDataPlaneMaterialization materialize_plugin_data_plane(
    const PluginDataPlaneFacts& facts);

[[nodiscard]] std::map<std::string, std::string> plugin_data_plane_envelope_attributes(
    const wire::PayloadEnvelope& envelope,
    std::string_view prefix);

}  // namespace openocean::process
