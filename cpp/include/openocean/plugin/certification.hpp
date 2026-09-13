#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <map>
#include <nlohmann/json_fwd.hpp>
#include <string>
#include <string_view>
#include <vector>

#include "openocean/base/result.hpp"
#include "openocean/base/status.hpp"

namespace openocean::plugin {

enum class ApkgValidationProfile : std::uint8_t {
    kStatic = 0,
    kInstall,
    kHealth,
    kSmoke,
    kFault,
    kResource,
    kFull,
};

[[nodiscard]] std::string_view to_string(ApkgValidationProfile profile) noexcept;
[[nodiscard]] Result<ApkgValidationProfile> parse_apkg_validation_profile(std::string_view text);

struct ApkgValidationOptions {
    std::filesystem::path package_root;
    ApkgValidationProfile profile = ApkgValidationProfile::kStatic;
    std::filesystem::path isolation_root;
    std::filesystem::path forbidden_plugin_store_root;
    bool cleanup_isolation_root = true;
    std::chrono::milliseconds health_timeout{5000};
    std::size_t max_stdout_bytes = 1024U * 1024U;
    std::size_t max_stderr_bytes = 64U * 1024U;
    std::size_t max_message_bytes = 1024U * 1024U;
    std::size_t shared_artifact_budget_bytes = 64U * 1024U * 1024U;
};

struct ApkgValidationCheck {
    std::string id;
    std::string phase;
    bool passed = false;
    Status status = Status::Ok();
    std::string detail;
    std::uint64_t duration_us = 0;
};

struct ApkgValidationResourceSummary {
    std::size_t peak_active_leases = 0;
    std::size_t peak_shared_bytes = 0;
    std::size_t final_active_leases = 0;
    std::size_t final_active_workers = 0;
    std::size_t final_shared_allocations = 0;
    std::size_t final_shared_bytes = 0;
    [[nodiscard]] bool quiescent() const noexcept;
};

struct ApkgValidationCleanupSummary {
    bool attempted = false;
    bool succeeded = false;
    std::string detail;
};

struct ApkgValidationReport {
    std::string format = "openocean.apkg_validation_report";
    std::uint32_t format_version = 1;
    ApkgValidationProfile profile = ApkgValidationProfile::kStatic;
    std::filesystem::path package_root;
    std::filesystem::path isolation_root;
    std::string plugin_id;
    std::string plugin_version;
    std::string abi_version;
    std::string package_digest;
    std::map<std::string, std::string> facts;
    std::vector<ApkgValidationCheck> checks;
    ApkgValidationResourceSummary resources;
    ApkgValidationCleanupSummary cleanup;
    Status status = Status::Ok();
    [[nodiscard]] bool ok() const noexcept;
};

class ApkgValidator {
public:
    [[nodiscard]] ApkgValidationReport validate(const ApkgValidationOptions& options) const;
};

[[nodiscard]] nlohmann::ordered_json apkg_validation_report_to_json(
    const ApkgValidationReport& report);

}  // namespace openocean::plugin
