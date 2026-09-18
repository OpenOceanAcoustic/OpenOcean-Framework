#include "openocean/contracts/adapter_contract.hpp"

#include <nlohmann/json.hpp>
#include <stdexcept>

#include "openocean/io/json.hpp"

namespace openocean::contracts {

namespace {

std::string snapshot_bool(bool value) { return value ? "true" : "false"; }

}  // namespace

ContractValidationResult AdapterManifest::validate() const {
    ContractValidationResult result;
    if (adapter_id.empty()) {
        result.add_error("OO-CONTRACT-ADAPTER-001", "adapter manifest requires adapter_id",
                         "adapter_id", "Declare a stable adapter id.");
    }
    if (version.empty()) {
        result.add_error("OO-CONTRACT-ADAPTER-002", "adapter manifest requires version", "version",
                         "Adapter version must participate in cache and snapshot facts.");
    }
    if (input_schema_id.empty()) {
        result.add_error("OO-CONTRACT-ADAPTER-003", "adapter manifest requires input_schema_id",
                         "input_schema_id", "Declare the input schema.");
    }
    if (output_schema_id.empty()) {
        result.add_error("OO-CONTRACT-ADAPTER-004", "adapter manifest requires output_schema_id",
                         "output_schema_id", "Declare the output schema.");
    }
    if (input_schema_id == output_schema_id && lossy) {
        result.add_error("OO-CONTRACT-ADAPTER-005",
                         "lossy adapter should not be declared for identical schemas", "lossy",
                         "Use direct binding for identical schemas.");
    }
    return result;
}

std::map<std::string, std::string> AdapterManifest::to_snapshot_attributes(
    std::string_view prefix) const {
    const std::string p(prefix);
    std::map<std::string, std::string> attrs;
    attrs[p + ".adapter_id"] = adapter_id;
    attrs[p + ".version"] = version;
    attrs[p + ".input_schema_id"] = input_schema_id;
    attrs[p + ".output_schema_id"] = output_schema_id;
    attrs[p + ".lossy"] = snapshot_bool(lossy);
    attrs[p + ".requires_confirmation"] = snapshot_bool(requires_confirmation);
    attrs[p + ".physical_assumption_count"] = std::to_string(physical_assumptions.size());
    for (std::size_t i = 0; i < physical_assumptions.size(); ++i) {
        attrs[p + ".physical_assumptions." + std::to_string(i)] = physical_assumptions[i];
    }
    return attrs;
}

std::string AdapterManifest::to_json() const { return to_json_object().dump(); }

nlohmann::json AdapterManifest::to_json_object() const {
    nlohmann::json j;
    j["adapter_id"] = adapter_id;
    j["version"] = version;
    j["input_schema_id"] = input_schema_id;
    j["output_schema_id"] = output_schema_id;
    j["lossy"] = lossy;
    j["requires_confirmation"] = requires_confirmation;
    j["physical_assumptions"] = physical_assumptions;
    return j;
}

Result<AdapterManifest> AdapterManifest::from_json(std::string_view json_text) noexcept {
    auto decoded = io::parse_json(json_text);
    if (!decoded.ok()) return Result<AdapterManifest>::Error(decoded.status());
    return from_json_object(decoded.value());
}
Result<AdapterManifest> AdapterManifest::from_json_object(const nlohmann::json& j) noexcept try {
    auto bounded = io::validate_json(j);
    if (!bounded.ok()) return Result<AdapterManifest>::Error(bounded);
    if (!j.is_object()) {
        return Result<AdapterManifest>::Error(ErrorCode::kParseError,
                                              "adapter manifest json is invalid");
    }
    if (j.contains("physical_assumptions") && !j.at("physical_assumptions").is_array())
        throw std::invalid_argument("physical_assumptions must be an array");
    AdapterManifest manifest;
    manifest.adapter_id = j.value("adapter_id", "");
    manifest.version = j.value("version", "");
    manifest.input_schema_id = j.value("input_schema_id", "");
    manifest.output_schema_id = j.value("output_schema_id", "");
    manifest.lossy = j.value("lossy", false);
    manifest.requires_confirmation = j.value("requires_confirmation", false);
    if (auto it = j.find("physical_assumptions"); it != j.end() && it->is_array()) {
        manifest.physical_assumptions = it->get<std::vector<std::string>>();
    }
    return Result<AdapterManifest>::Ok(std::move(manifest));
} catch (const std::exception& error) {
    return Result<AdapterManifest>::Error(ErrorCode::kParseError, error.what());
} catch (...) {
    return Result<AdapterManifest>::Error(ErrorCode::kParseError, "invalid AdapterManifest JSON");
}

bool AdapterManifest::operator==(const AdapterManifest& rhs) const noexcept {
    return adapter_id == rhs.adapter_id && version == rhs.version &&
           input_schema_id == rhs.input_schema_id && output_schema_id == rhs.output_schema_id &&
           lossy == rhs.lossy && requires_confirmation == rhs.requires_confirmation &&
           physical_assumptions == rhs.physical_assumptions;
}

ContractValidationResult AdapterRegistry::register_adapter(AdapterManifest manifest) {
    auto result = manifest.validate();
    if (!result.ok()) return result;
    if (find_by_id(manifest.adapter_id) != nullptr) {
        result.add_error("OO-CONTRACT-ADAPTER-006", "adapter id is already registered",
                         "adapter_id", "Register each adapter id only once.");
        return result;
    }
    adapters_.push_back(std::move(manifest));
    return result;
}

std::vector<const AdapterManifest*> AdapterRegistry::find_adapters(
    std::string_view input_schema_id, std::string_view output_schema_id) const {
    std::vector<const AdapterManifest*> matches;
    for (const auto& adapter : adapters_) {
        if (adapter.input_schema_id == input_schema_id &&
            adapter.output_schema_id == output_schema_id) {
            matches.push_back(&adapter);
        }
    }
    return matches;
}

const AdapterManifest* AdapterRegistry::find_by_id(std::string_view adapter_id) const noexcept {
    for (const auto& adapter : adapters_) {
        if (adapter.adapter_id == adapter_id) return &adapter;
    }
    return nullptr;
}

std::string_view to_string(ContractDryRunStatus status) noexcept {
    switch (status) {
        case ContractDryRunStatus::kDirectBinding:
            return "direct_binding";
        case ContractDryRunStatus::kAdapterAvailable:
            return "adapter_available";
        case ContractDryRunStatus::kLossyNeedsConfirmation:
            return "lossy_needs_confirmation";
        case ContractDryRunStatus::kRejected:
            return "rejected";
    }
    return "rejected";
}

ContractDryRunResult dry_run_connection(std::string_view upstream_schema_id,
                                        std::string_view downstream_schema_id,
                                        const AdapterRegistry& registry,
                                        bool lossy_conversion_confirmed) {
    ContractDryRunResult result;
    if (upstream_schema_id.empty() || downstream_schema_id.empty()) {
        result.status = ContractDryRunStatus::kRejected;
        result.validation.add_error(
            "OO-CONTRACT-DRYRUN-002", "dry-run requires both upstream and downstream schema ids",
            "schema_id", "Declare schema ids before checking connection compatibility.");
        return result;
    }
    if (upstream_schema_id == downstream_schema_id) {
        result.status = ContractDryRunStatus::kDirectBinding;
        return result;
    }

    const auto adapters = registry.find_adapters(upstream_schema_id, downstream_schema_id);
    if (!adapters.empty()) {
        result.adapter = adapters.front();
        if ((result.adapter->lossy || result.adapter->requires_confirmation) &&
            !lossy_conversion_confirmed) {
            result.status = ContractDryRunStatus::kLossyNeedsConfirmation;
            return result;
        }
        result.status = ContractDryRunStatus::kAdapterAvailable;
        return result;
    }

    result.status = ContractDryRunStatus::kRejected;
    result.validation.add_error(
        "OO-CONTRACT-DRYRUN-001", "no direct binding or registered adapter is available", "adapter",
        "Register an adapter, add declarative mapping, or choose compatible schemas.");
    return result;
}

}  // namespace openocean::contracts
