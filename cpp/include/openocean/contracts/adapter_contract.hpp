#pragma once

#include <map>
#include <nlohmann/json.hpp>
#include <string>
#include <string_view>
#include <vector>

#include "artifact_ref.hpp"
#include "contract_validation.hpp"
#include "openocean/base/result.hpp"

namespace openocean::contracts {

struct AdapterManifest {
    std::string adapter_id;
    std::string version;
    std::string input_schema_id;
    std::string output_schema_id;
    bool lossy = false;
    bool requires_confirmation = false;
    std::vector<std::string> physical_assumptions;

    [[nodiscard]] ContractValidationResult validate() const;
    [[nodiscard]] std::map<std::string, std::string> to_snapshot_attributes(
        std::string_view prefix) const;
    [[nodiscard]] nlohmann::json to_json_object() const;
    [[nodiscard]] static Result<AdapterManifest> from_json_object(
        const nlohmann::json& value) noexcept;
    [[nodiscard]] std::string to_json() const;
    [[nodiscard]] static Result<AdapterManifest> from_json(std::string_view json_text) noexcept;

    [[nodiscard]] bool operator==(const AdapterManifest& rhs) const noexcept;
    [[nodiscard]] bool operator!=(const AdapterManifest& rhs) const noexcept {
        return !(*this == rhs);
    }
};

class AdapterRegistry {
public:
    [[nodiscard]] ContractValidationResult register_adapter(AdapterManifest manifest);
    [[nodiscard]] std::vector<const AdapterManifest*> find_adapters(
        std::string_view input_schema_id, std::string_view output_schema_id) const;
    [[nodiscard]] const AdapterManifest* find_by_id(std::string_view adapter_id) const noexcept;
    [[nodiscard]] std::size_t size() const noexcept { return adapters_.size(); }

private:
    std::vector<AdapterManifest> adapters_;
};

enum class ContractDryRunStatus {
    kRejected = 0,
    kDirectBinding,
    kAdapterAvailable,
    kLossyNeedsConfirmation,
};

[[nodiscard]] std::string_view to_string(ContractDryRunStatus status) noexcept;

struct ContractDryRunResult {
    ContractDryRunStatus status = ContractDryRunStatus::kRejected;
    const AdapterManifest* adapter = nullptr;
    ContractValidationResult validation;
};

[[nodiscard]] ContractDryRunResult dry_run_connection(std::string_view upstream_schema_id,
                                                      std::string_view downstream_schema_id,
                                                      const AdapterRegistry& registry,
                                                      bool lossy_conversion_confirmed);

}  // namespace openocean::contracts
