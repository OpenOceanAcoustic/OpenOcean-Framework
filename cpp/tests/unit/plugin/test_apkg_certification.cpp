#include <catch2/catch_test_macros.hpp>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>

#include "openocean/plugin/certification.hpp"
#include "openocean/plugin/sdk.hpp"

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

std::filesystem::path build_candidate_without_fault_fixture(const TempRoot& temp) {
    const std::filesystem::path worker = OO_PROCESS_POOL_MOCK_WORKER_PATH;
    REQUIRE(std::filesystem::is_regular_file(worker));
    auto package = build_core_chain_process_worker_package(worker.string());
    REQUIRE(package.ok());
    package.certification_fault_fixture.reset();
    const auto root = temp.path / "candidate-without-fault-fixture.apkg";
    auto built = build_apkg_package(package, root);
    REQUIRE(built.ok());
    return root;
}

std::filesystem::path build_candidate_with_one_fault(const TempRoot& temp) {
    const std::filesystem::path worker = OO_PROCESS_POOL_MOCK_WORKER_PATH;
    REQUIRE(std::filesystem::is_regular_file(worker));
    auto package = build_core_chain_process_worker_package(worker.string());
    REQUIRE(package.ok());
    REQUIRE(package.certification_fault_fixture.has_value());
    const auto bad_json = package.certification_fault_fixture->cases.at(2);
    package.certification_fault_fixture->cases = {bad_json};
    const auto root = temp.path / "candidate-with-one-fault.apkg";
    auto built = build_apkg_package(package, root);
    REQUIRE(built.ok());
    return root;
}

const ApkgValidationCheck* find_check(const ApkgValidationReport& report, std::string_view id) {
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
    REQUIRE(parse_apkg_validation_profile("health").value() == ApkgValidationProfile::kHealth);
    REQUIRE(parse_apkg_validation_profile("unknown").is_error());
}

TEST_CASE("APKG certification: report JSON replaces invalid UTF-8 diagnostics",
          "[unit][plugin][certification][defensive]") {
    ApkgValidationReport report;
    report.checks.push_back({"worker.output", "health", false, Status::Ok(),
                             std::string(1, static_cast<char>(0xC1)), 1});

    const auto json = apkg_validation_report_to_json(report);
    REQUIRE_NOTHROW(json.dump());
    REQUIRE(json.at("checks").at(0).at("detail").get<std::string>() !=
            std::string(1, static_cast<char>(0xC1)));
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
    std::ofstream(candidate / "package.json", std::ios::binary | std::ios::trunc) << "{}";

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
    REQUIRE(std::filesystem::is_regular_file(options.isolation_root / "snapshots" /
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

TEST_CASE("APKG certification: fault profile fails closed without a declared fixture",
          "[unit][plugin][certification][fault][defensive]") {
    TempRoot temp;
    ApkgValidationOptions options;
    options.package_root = build_candidate_without_fault_fixture(temp);
    options.profile = ApkgValidationProfile::kFault;
    options.isolation_root = temp.path / "isolated_fault_missing";

    const auto report = ApkgValidator{}.validate(options);
    INFO(apkg_validation_report_to_json(report).dump(2));
    REQUIRE_FALSE(report.ok());
    const auto* fixture = find_check(report, "fault.fixture");
    REQUIRE(fixture != nullptr);
    REQUIRE_FALSE(fixture->passed);
    REQUIRE(report.status.code() == ErrorCode::kFieldMissing);
}

TEST_CASE("APKG certification: fault profile executes only declared cases and recovers",
          "[unit][plugin][certification][fault][integration]") {
    TempRoot temp;
    ApkgValidationOptions options;
    options.package_root = build_candidate(temp);
    options.profile = ApkgValidationProfile::kFault;
    options.isolation_root = temp.path / "isolated_fault";
    options.cleanup_isolation_root = false;

    const auto report = ApkgValidator{}.validate(options);
    INFO(apkg_validation_report_to_json(report).dump(2));
    REQUIRE(report.ok());
    REQUIRE(report.facts.at("fault.fixture_format") == kCertificationFaultFixtureFormat);
    REQUIRE(report.facts.at("fault.fixture_version") == "1");
    REQUIRE(report.facts.at("fault.case_count") == "5");

    for (const auto* id : {"crash", "timeout", "bad-json", "request-id", "output-limit"}) {
        const auto prefix = std::string("fault.") + id;
        REQUIRE(find_check(report, prefix + ".expected_failure") != nullptr);
        REQUIRE(find_check(report, prefix + ".post_fault_quiescent") != nullptr);
        REQUIRE(find_check(report, prefix + ".healthy_recovery") != nullptr);
        REQUIRE(find_check(report, prefix + ".final_quiescent") != nullptr);
        REQUIRE(find_check(report, prefix + ".expected_failure")->passed);
        REQUIRE(find_check(report, prefix + ".post_fault_quiescent")->passed);
        REQUIRE(find_check(report, prefix + ".healthy_recovery")->passed);
        REQUIRE(find_check(report, prefix + ".final_quiescent")->passed);
    }
    REQUIRE(report.resources.quiescent());
}

TEST_CASE("APKG certification: fault profile never invents undeclared cases",
          "[unit][plugin][certification][fault][defensive]") {
    TempRoot temp;
    ApkgValidationOptions options;
    options.package_root = build_candidate_with_one_fault(temp);
    options.profile = ApkgValidationProfile::kFault;
    options.isolation_root = temp.path / "isolated_one_fault";

    const auto report = ApkgValidator{}.validate(options);
    INFO(apkg_validation_report_to_json(report).dump(2));
    REQUIRE(report.ok());
    REQUIRE(report.facts.at("fault.case_count") == "1");
    REQUIRE(report.facts.at("fault.executed_case_ids") == "bad-json");
    REQUIRE(find_check(report, "fault.bad-json.expected_failure") != nullptr);
    REQUIRE(find_check(report, "fault.crash.expected_failure") == nullptr);
    REQUIRE(find_check(report, "fault.timeout.expected_failure") == nullptr);
}

TEST_CASE("APKG certification: recovery computation has its own runtime budget",
          "[unit][plugin][certification][fault][defensive]") {
    TempRoot temp;
    auto package = build_core_chain_process_worker_package(OO_PROCESS_POOL_MOCK_WORKER_PATH);
    REQUIRE(package.ok());
    auto& fixture = *package.certification_fault_fixture;
    fixture.cases = {fixture.cases.at(2)};
    fixture.healthy_payload_json = R"({"mode":"sleep","ms":1200})";
    auto built = build_apkg_package(package, temp.path / "slow-recovery.apkg");
    REQUIRE(built.ok());
    ApkgValidationOptions options;
    options.package_root = built.value().package_root;
    options.isolation_root = temp.path / "isolation";
    options.profile = ApkgValidationProfile::kFault;
    options.health_timeout = std::chrono::milliseconds{1000};
    const auto report = ApkgValidator{}.validate(options);
    INFO(apkg_validation_report_to_json(report).dump(2));
    REQUIRE(report.ok());
    REQUIRE(find_check(report, "fault.bad-json.healthy_recovery")->passed);
    REQUIRE(report.facts.at("fault.bad-json.recovery_run_timeout_ms") == "120000");
    REQUIRE(report.resources.quiescent());
}

TEST_CASE("APKG certification: failed recovery retains the process diagnostic",
          "[unit][plugin][certification][fault][defensive]") {
    TempRoot temp;
    auto package = build_core_chain_process_worker_package(OO_PROCESS_POOL_MOCK_WORKER_PATH);
    REQUIRE(package.ok());
    auto& fixture = *package.certification_fault_fixture;
    fixture.cases = {fixture.cases.at(2)};
    fixture.healthy_payload_json = R"({"mode":"mismatch"})";
    auto built = build_apkg_package(package, temp.path / "failed-recovery.apkg");
    REQUIRE(built.ok());
    ApkgValidationOptions options;
    options.package_root = built.value().package_root;
    options.isolation_root = temp.path / "isolation";
    options.profile = ApkgValidationProfile::kFault;
    const auto report = ApkgValidator{}.validate(options);
    REQUIRE_FALSE(report.ok());
    const auto* recovery = find_check(report, "fault.bad-json.healthy_recovery");
    REQUIRE(recovery != nullptr);
    REQUIRE_FALSE(recovery->passed);
    REQUIRE(recovery->status.field_path() == "request_id");
    REQUIRE(recovery->status.message().find("request_id") != std::string::npos);
    REQUIRE(report.resources.quiescent());
}

TEST_CASE("APKG certification: full profile composes every certification phase",
          "[unit][plugin][certification][full][integration]") {
    TempRoot temp;
    ApkgValidationOptions options;
    options.package_root = build_candidate(temp);
    options.profile = ApkgValidationProfile::kFull;
    options.isolation_root = temp.path / "isolated_full";

    const auto report = ApkgValidator{}.validate(options);
    INFO(apkg_validation_report_to_json(report).dump(2));
    REQUIRE(report.ok());
    REQUIRE(find_check(report, "static.package.inspect") != nullptr);
    REQUIRE(find_check(report, "install.isolated_store") != nullptr);
    REQUIRE(find_check(report, "health.worker_handshake") != nullptr);
    REQUIRE(find_check(report, "smoke.runner") != nullptr);
    REQUIRE(find_check(report, "fault.fixture") != nullptr);
    REQUIRE(find_check(report, "fault.crash.expected_failure") != nullptr);
    REQUIRE(find_check(report, "resource.full_quiescent") != nullptr);
    REQUIRE(report.resources.quiescent());
    REQUIRE(report.cleanup.succeeded);
}
