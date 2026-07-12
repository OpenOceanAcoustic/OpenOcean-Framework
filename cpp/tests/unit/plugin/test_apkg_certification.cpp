#include "openocean/plugin/certification.hpp"
#include "openocean/plugin/sdk.hpp"

#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>

using namespace openocean;
using namespace openocean::plugin;

namespace {

struct TempRoot {
    TempRoot() {
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        path = std::filesystem::temp_directory_path() /
               ("openocean_apkg_certification_" + std::to_string(stamp));
        std::filesystem::create_directories(path);
    }

    ~TempRoot() {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
    }

    std::filesystem::path path;
};

std::filesystem::path build_candidate(const TempRoot& temp) {
    const std::filesystem::path worker = OO_PROCESS_POOL_MOCK_WORKER_PATH;
    REQUIRE(std::filesystem::is_regular_file(worker));
    auto package = build_core_chain_process_worker_package(worker.string());
    REQUIRE(package.ok());
    const auto root = temp.path / "candidate.apkg";
    auto built = build_apkg_package(package, root);
    REQUIRE(built.ok());
    return root;
}

const ApkgValidationCheck* find_check(const ApkgValidationReport& report,
                                      std::string_view id) {
    for (const auto& check : report.checks) {
        if (check.id == id) return &check;
    }
    return nullptr;
}

}  // namespace

TEST_CASE("APKG certification: profiles have stable strict names",
          "[unit][plugin][certification]") {
    REQUIRE(to_string(ApkgValidationProfile::kStatic) == "static");
    REQUIRE(to_string(ApkgValidationProfile::kInstall) == "install");
    REQUIRE(to_string(ApkgValidationProfile::kHealth) == "health");
    REQUIRE(to_string(ApkgValidationProfile::kSmoke) == "smoke");
    REQUIRE(to_string(ApkgValidationProfile::kFault) == "fault");
    REQUIRE(to_string(ApkgValidationProfile::kResource) == "resource");
    REQUIRE(to_string(ApkgValidationProfile::kFull) == "full");
    REQUIRE(parse_apkg_validation_profile("health").value() ==
            ApkgValidationProfile::kHealth);
    REQUIRE(parse_apkg_validation_profile("unknown").is_error());
}

TEST_CASE("APKG certification: static profile produces ordered admission facts",
          "[unit][plugin][certification]") {
    TempRoot temp;
    ApkgValidationOptions options;
    options.package_root = build_candidate(temp);
    options.profile = ApkgValidationProfile::kStatic;
    options.isolation_root = temp.path / "isolation";

    ApkgValidator validator;
    auto report = validator.validate(options);
    INFO(apkg_validation_report_to_json(report).dump(2));
    REQUIRE(report.ok());
    REQUIRE(report.format == "openocean.apkg_validation_report");
    REQUIRE(report.format_version == 1);
    REQUIRE(report.profile == ApkgValidationProfile::kStatic);
    REQUIRE(report.plugin_id == "openocean.example.core_chain");
    REQUIRE_FALSE(report.package_digest.empty());
    REQUIRE(find_check(report, "static.package.inspect") != nullptr);
    REQUIRE(find_check(report, "static.stable_abi") != nullptr);
    REQUIRE(find_check(report, "static.runtime") != nullptr);
    REQUIRE(report.cleanup.attempted == false);

    const auto json = apkg_validation_report_to_json(report);
    REQUIRE(json.at("ok") == true);
    REQUIRE(json.at("profile") == "static");
    REQUIRE(json.at("checks").is_array());
}

TEST_CASE("APKG certification: malformed candidates fail without dynamic side effects",
          "[unit][plugin][certification][defensive]") {
    TempRoot temp;
    const auto candidate = build_candidate(temp);
    std::ofstream(candidate / "package.json", std::ios::binary | std::ios::trunc)
        << "{}";

    ApkgValidationOptions options;
    options.package_root = candidate;
    options.profile = ApkgValidationProfile::kInstall;
    options.isolation_root = temp.path / "isolation";

    auto report = ApkgValidator{}.validate(options);
    REQUIRE_FALSE(report.ok());
    REQUIRE(find_check(report, "static.package.inspect") != nullptr);
    REQUIRE_FALSE(std::filesystem::exists(options.isolation_root));
}

TEST_CASE("APKG certification: install profile is isolated and cleaned",
          "[unit][plugin][certification][integration]") {
    TempRoot temp;
    const auto formal_store = temp.path / "formal_store";
    std::filesystem::create_directories(formal_store);
    std::ofstream(formal_store / "sentinel.txt") << "untouched";

    ApkgValidationOptions options;
    options.package_root = build_candidate(temp);
    options.profile = ApkgValidationProfile::kInstall;
    options.isolation_root = temp.path / "isolated_certification";
    options.forbidden_plugin_store_root = formal_store;
    options.cleanup_isolation_root = true;

    auto report = ApkgValidator{}.validate(options);
    INFO(apkg_validation_report_to_json(report).dump(2));
    REQUIRE(report.ok());
    REQUIRE(find_check(report, "install.isolated_store") != nullptr);
    REQUIRE(find_check(report, "install.registry_readback") != nullptr);
    REQUIRE(report.cleanup.attempted);
    REQUIRE(report.cleanup.succeeded);
    REQUIRE_FALSE(std::filesystem::exists(options.isolation_root));
    REQUIRE(std::filesystem::is_regular_file(formal_store / "sentinel.txt"));
}

TEST_CASE("APKG certification: health profile drains process and shared resources",
          "[unit][plugin][certification][integration]") {
    TempRoot temp;
    ApkgValidationOptions options;
    options.package_root = build_candidate(temp);
    options.profile = ApkgValidationProfile::kHealth;
    options.isolation_root = temp.path / "isolated_health";
    options.cleanup_isolation_root = true;

    auto report = ApkgValidator{}.validate(options);
    INFO(apkg_validation_report_to_json(report).dump(2));
    REQUIRE(report.ok());
    REQUIRE(find_check(report, "health.runtime_resolve") != nullptr);
    REQUIRE(find_check(report, "health.worker_handshake") != nullptr);
    REQUIRE(find_check(report, "resource.quiescent") != nullptr);
    REQUIRE(report.resources.final_active_leases == 0);
    REQUIRE(report.resources.final_active_workers == 0);
    REQUIRE(report.resources.final_shared_allocations == 0);
    REQUIRE(report.cleanup.succeeded);
}

TEST_CASE("APKG certification: smoke profile executes packaged sample through Runner",
          "[unit][plugin][certification][integration]") {
    TempRoot temp;
    ApkgValidationOptions options;
    options.package_root = build_candidate(temp);
    options.profile = ApkgValidationProfile::kSmoke;
    options.isolation_root = temp.path / "isolated_smoke";
    options.cleanup_isolation_root = false;

    auto report = ApkgValidator{}.validate(options);
    INFO(apkg_validation_report_to_json(report).dump(2));
    REQUIRE(report.ok());
    REQUIRE(find_check(report, "smoke.runner") != nullptr);
    REQUIRE(report.facts.at("smoke.snapshot_digest").find("xxh") == 0);
    REQUIRE(std::filesystem::is_regular_file(options.isolation_root /
                                             "snapshots" /
                                             "certification-smoke.snapshot.json"));
}

TEST_CASE("APKG certification: resource profile certifies smoke quiescence without fault fixture",
          "[unit][plugin][certification][integration]") {
    TempRoot temp;
    ApkgValidationOptions options;
    options.package_root = build_candidate(temp);
    options.profile = ApkgValidationProfile::kResource;
    options.isolation_root = temp.path / "isolated_resource";

    auto report = ApkgValidator{}.validate(options);
    INFO(apkg_validation_report_to_json(report).dump(2));
    REQUIRE(report.ok());
    REQUIRE(report.resources.quiescent());
    REQUIRE(find_check(report, "smoke.runner") != nullptr);
    REQUIRE(find_check(report, "fault.matrix") == nullptr);
}

TEST_CASE("APKG certification: isolation cannot overlap a formal plugin store",
          "[unit][plugin][certification][defensive]") {
    TempRoot temp;
    const auto formal_store = temp.path / "formal_store";
    std::filesystem::create_directories(formal_store);

    ApkgValidationOptions options;
    options.package_root = build_candidate(temp);
    options.profile = ApkgValidationProfile::kInstall;
    options.forbidden_plugin_store_root = formal_store;
    options.isolation_root = formal_store / "validator";

    auto report = ApkgValidator{}.validate(options);
    INFO(apkg_validation_report_to_json(report).dump(2));
    REQUIRE_FALSE(report.ok());
    const auto* check = find_check(report, "isolation.boundary");
    REQUIRE(check != nullptr);
    REQUIRE_FALSE(check->passed);
}
