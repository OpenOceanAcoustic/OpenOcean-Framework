#include "openocean/plugin/certification.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <filesystem>
#include <nlohmann/json.hpp>
#include <system_error>

#include "openocean/app/openocean_engine.hpp"
#include "openocean/artifact/shared_artifact_store.hpp"
#include "openocean/io/json.hpp"
#include "openocean/plugin/runtime_resolver.hpp"
#include "openocean/plugin/sdk.hpp"
#include "openocean/process/process_pool.hpp"
#include "openocean/provenance/provenance_writer.hpp"
#include "openocean/wire/stable_abi.hpp"

namespace openocean::plugin {
namespace {
namespace fs = std::filesystem;
using Json = nlohmann::ordered_json;
using Clock = std::chrono::steady_clock;

Status error(ErrorCode code, std::string message) {
    return Status::Error(code, std::move(message), "plugin.certification");
}

bool needs_install(ApkgValidationProfile profile) noexcept {
    return profile != ApkgValidationProfile::kStatic;
}

bool needs_health(ApkgValidationProfile profile) noexcept {
    return profile != ApkgValidationProfile::kStatic && profile != ApkgValidationProfile::kInstall;
}

bool needs_smoke(ApkgValidationProfile profile) noexcept {
    return profile == ApkgValidationProfile::kSmoke ||
           profile == ApkgValidationProfile::kResource || profile == ApkgValidationProfile::kFull;
}

bool needs_fault(ApkgValidationProfile profile) noexcept {
    return profile == ApkgValidationProfile::kFault || profile == ApkgValidationProfile::kFull;
}

void check(ApkgValidationReport& report, std::string id, std::string phase, bool passed,
           std::string detail = {}, Status status = Status::Ok(),
           Clock::time_point started = Clock::now()) {
    const auto elapsed =
        std::chrono::duration_cast<std::chrono::microseconds>(Clock::now() - started).count();
    report.checks.push_back({std::move(id), std::move(phase), passed,
                             passed ? Status::Ok() : std::move(status), std::move(detail),
                             static_cast<std::uint64_t>(std::max<std::int64_t>(0, elapsed))});
}

bool has_file(const ApkgPackage& package, std::string_view path) {
    return std::any_of(package.files.begin(), package.files.end(), [&](const auto& file) {
        return file.relative_path.generic_string() == path;
    });
}

bool has_prefix_suffix(const ApkgPackage& package, std::string_view prefix,
                       std::string_view suffix) {
    return std::any_of(package.files.begin(), package.files.end(), [&](const auto& file) {
        const auto path = file.relative_path.generic_string();
        return path.rfind(prefix, 0) == 0 && path.size() >= suffix.size() &&
               path.compare(path.size() - suffix.size(), suffix.size(), suffix) == 0;
    });
}

const GeneratedFile* file_at(const ApkgPackage& package, std::string_view path) {
    const auto it = std::find_if(package.files.begin(), package.files.end(), [&](const auto& file) {
        return file.relative_path.generic_string() == path;
    });
    return it == package.files.end() ? nullptr : &*it;
}

Result<Json> package_metadata(const ApkgPackage& package) {
    const auto* file = file_at(package, "package.json");
    if (file == nullptr)
        return Result<Json>::Error(ErrorCode::kFieldMissing, "package.json is missing");
    auto value = io::parse_json(file->content);
    if (!value.ok()) return Result<Json>::Error(value.status());
    if (!value.value().is_object())
        return Result<Json>::Error(ErrorCode::kTypeMismatch, "package.json must be an object");
    return Result<Json>::Ok(Json(std::move(value).value()));
}

fs::path normalized(const fs::path& path) {
    std::error_code ec;
    const auto value = fs::absolute(path, ec);
    return (ec ? path : value).lexically_normal();
}

std::string comparable(const fs::path& path) {
    auto value = normalized(path).generic_string();
#ifdef _WIN32
    std::transform(value.begin(), value.end(), value.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
#endif
    return value;
}

bool inside(const fs::path& candidate, const fs::path& parent) {
    const auto child = comparable(candidate);
    auto base = comparable(parent);
    if (child == base) return true;
    if (!base.empty() && base.back() != '/') base.push_back('/');
    return child.rfind(base, 0) == 0;
}

bool static_checks(ApkgValidationReport& report, const ApkgPackage& package) {
    auto decoded_metadata = package_metadata(package);
    if (!decoded_metadata.ok()) {
        check(report, "package.metadata", "static", false, "package metadata is invalid",
              decoded_metadata.status());
        return false;
    }
    const auto& metadata = decoded_metadata.value();
    const auto abi = metadata.value("stable_abi_version", std::string{});
    const auto encoding = metadata.value("payload_encoding", std::string{});
    const bool schema = has_prefix_suffix(package, "schemas/", ".json");
    const bool interface_file = has_prefix_suffix(package, "interfaces/", ".json");
    const bool editor = has_prefix_suffix(package, "editor/payloads/", ".json");
    const bool samples = has_file(package, "samples/graph.json") &&
                         has_file(package, "samples/input.json") &&
                         has_file(package, "samples/test_payload.json");
    const bool process = has_prefix_suffix(package, "stubs/process/", ".json");
    const bool command = has_prefix_suffix(package, "stubs/command/", ".json");
    const bool runtime =
        std::any_of(package.files.begin(), package.files.end(), [](const auto& file) {
            return file.relative_path.generic_string().rfind("runtime/", 0) == 0;
        });
    bool blueprint_program = false;
    if (const auto* spec_file = file_at(package, "package-spec.json"); spec_file != nullptr) {
        auto spec = plugin_package_spec_from_json(spec_file->content);
        blueprint_program =
            spec.ok() && spec.value().execution.kind == PackageExecutionKind::kBlueprintProgram;
    }
    const bool blueprint_assets = std::any_of(
        package.files.begin(), package.files.end(),
        [](const auto& file) { return file.kind == GeneratedFileKind::kBlueprintAsset; });
    const bool dependency_lock = has_file(package, "dependencies.lock.json");
    const auto* fault_file = file_at(package, kCertificationFaultFixturePath);
    const auto certification = metadata.value("certification", Json::object());
    const bool fault_declared =
        certification.is_object() &&
        certification.value("fault_fixture_path", std::string{}) == kCertificationFaultFixturePath;
    bool fault_fixture_valid = fault_file == nullptr && !fault_declared;
    if (fault_file != nullptr && fault_declared) {
        const auto parsed = certification_fault_fixture_from_json(fault_file->content);
        fault_fixture_valid =
            parsed.ok() &&
            certification.value("fault_fixture_format", std::string{}) ==
                kCertificationFaultFixtureFormat &&
            certification.value("fault_fixture_version", 0U) == kCertificationFaultFixtureVersion;
    }
    check(report, "static.package.metadata", "static", metadata.is_object(), "package.json",
          error(ErrorCode::kParseError, "invalid package.json"));
    check(report, "static.stable_abi", "static", abi == wire::kStableAbiVersion, abi,
          error(ErrorCode::kPluginVersionMismatch, "unsupported Stable ABI"));
    check(report, "static.payload_encoding", "static", encoding == wire::kStablePayloadEncoding,
          encoding, error(ErrorCode::kSchemaViolation, "unsupported payload encoding"));
    check(report, "static.schema_interface", "static", schema && interface_file && editor,
          "schema/interface/editor",
          error(ErrorCode::kSchemaViolation, "missing schema, interface, or editor metadata"));
    check(report, "static.samples", "static", blueprint_program || samples,
          blueprint_program ? "composite Blueprint assets" : "graph/input/test payload",
          error(ErrorCode::kFieldMissing, "missing certification samples"));
    const bool runtime_valid = blueprint_program ? blueprint_assets && dependency_lock
                                                 : (process || command) && (!process || runtime);
    check(report, "static.runtime", "static", runtime_valid,
          blueprint_program ? "blueprint_program"
                            : (process ? "process" : (command ? "command" : "missing")),
          error(ErrorCode::kFieldMissing,
                blueprint_program ? "missing composite Blueprint asset or dependency lock"
                                  : "missing runtime stub or process binary"));
    check(report, "static.certification_fault_fixture", "static", fault_fixture_valid,
          fault_file == nullptr ? "not declared" : std::string(kCertificationFaultFixturePath),
          error(ErrorCode::kSchemaViolation,
                "certification fault fixture declaration is inconsistent"));
    report.facts["stable_abi_version"] = abi;
    report.facts["payload_encoding"] = encoding;
    report.facts["runtime_kind"] = blueprint_program
                                       ? "blueprint_program"
                                       : (process ? "process" : (command ? "command" : "unknown"));
    report.facts["interface_count"] =
        std::to_string(metadata.contains("interfaces") && metadata.at("interfaces").is_array()
                           ? metadata.at("interfaces").size()
                           : 0U);
    report.facts["has_process_stub"] = process ? "true" : "false";
    report.facts["has_runtime_binary"] = runtime ? "true" : "false";
    report.facts["has_editor_yaml"] =
        has_prefix_suffix(package, "editor/payloads/", ".yaml") ? "true" : "false";
    report.facts["has_test_payload"] =
        has_file(package, "samples/test_payload.json") ? "true" : "false";
    report.facts["has_sdk_log"] =
        has_file(package, "logs/README.md") && has_file(package, "logs/openocean_sdk.log.example")
            ? "true"
            : "false";
    report.facts["has_certification_fault_fixture"] = fault_file != nullptr ? "true" : "false";
    return std::all_of(report.checks.begin(), report.checks.end(),
                       [](const auto& item) { return item.passed; });
}

bool pool_and_store_quiescent(const process::ProcessPoolStats& pool,
                              const artifact::SharedArtifactStats& shared) {
    return pool.active_leases == 0 && pool.active_workers == 0 && shared.active_allocations == 0 &&
           shared.total_bytes == 0;
}

void update_resource_summary(ApkgValidationReport& report, const process::ProcessPoolStats& pool,
                             const artifact::SharedArtifactStats& shared) {
    report.resources.peak_active_leases =
        std::max(report.resources.peak_active_leases, pool.peak_active_leases);
    report.resources.peak_shared_bytes =
        std::max(report.resources.peak_shared_bytes, shared.peak_bytes);
    report.resources.final_active_leases = pool.active_leases;
    report.resources.final_active_workers = pool.active_workers;
    report.resources.final_shared_allocations = shared.active_allocations;
    report.resources.final_shared_bytes = shared.total_bytes;
}

void retain_first_failure(ApkgValidationReport& report) {
    if (report.status.ok() && !report.checks.empty() && !report.checks.back().passed) {
        report.status = report.checks.back().status;
    }
}

bool run_fault_matrix(ApkgValidationReport& report, const ApkgValidationOptions& options,
                      const ApkgPackage& package, const fs::path& store_root) {
    const auto* fixture_file = file_at(package, kCertificationFaultFixturePath);
    if (fixture_file == nullptr) {
        const auto status =
            error(ErrorCode::kFieldMissing,
                  "fault profile requires a candidate-declared certification fixture");
        check(report, "fault.fixture", "fault", false,
              "candidate package did not declare a fault fixture", status);
        retain_first_failure(report);
        return false;
    }

    auto decoded_metadata = package_metadata(package);
    if (!decoded_metadata.ok()) {
        check(report, "package.metadata", "static", false, "package metadata is invalid",
              decoded_metadata.status());
        return false;
    }
    const auto& metadata = decoded_metadata.value();
    const auto certification = metadata.value("certification", Json::object());
    const bool declaration_matches =
        certification.is_object() &&
        certification.value("fault_fixture_path", std::string{}) ==
            kCertificationFaultFixturePath &&
        certification.value("fault_fixture_format", std::string{}) ==
            kCertificationFaultFixtureFormat &&
        certification.value("fault_fixture_version", 0U) == kCertificationFaultFixtureVersion;
    auto fixture_result = certification_fault_fixture_from_json(fixture_file->content);
    if (!declaration_matches || fixture_result.is_error()) {
        const auto status =
            fixture_result.is_error()
                ? fixture_result.status()
                : error(ErrorCode::kSchemaViolation,
                        "fault fixture metadata does not match package declaration");
        check(report, "fault.fixture", "fault", false,
              "fault fixture declaration or content is invalid", status);
        retain_first_failure(report);
        return false;
    }

    const auto fixture = std::move(fixture_result).value();
    check(report, "fault.fixture", "fault", true, std::string(kCertificationFaultFixturePath));
    report.facts["fault.fixture_format"] = fixture.format;
    report.facts["fault.fixture_version"] = std::to_string(fixture.format_version);
    report.facts["fault.case_count"] = std::to_string(fixture.cases.size());
    std::string executed_case_ids;
    for (const auto& fault : fixture.cases) {
        if (!executed_case_ids.empty()) executed_case_ids.push_back(',');
        executed_case_ids += fault.id;
    }
    report.facts["fault.executed_case_ids"] = std::move(executed_case_ids);

    bool all_passed = true;
    for (const auto& fault : fixture.cases) {
        const auto prefix = "fault." + fault.id;
        artifact::SharedArtifactBudget budget{options.shared_artifact_budget_bytes,
                                              options.shared_artifact_budget_bytes,
                                              options.shared_artifact_budget_bytes};
        artifact::SharedArtifactStore shared_store(budget, 1);
        process::ProcessPoolPolicy policy;
        policy.max_workers = 1;
        policy.lease_timeout = options.health_timeout;
        policy.reset_after_run = true;
        process::ProcessPoolManager pool(policy);

        RuntimeResolveOptions resolve_options{
            store_root,
            report.plugin_id,
            report.plugin_version,
            options.isolation_root / "process" / "fault" / fault.id,
            &shared_store,
            {}};
        auto resolved = resolve_process_worker_runtime(resolve_options);
        bool expected_failure = false;
        if (resolved.is_error()) {
            check(report, prefix + ".expected_failure", "fault", false,
                  "runtime resolution failed before the declared fault was executed",
                  resolved.status());
            retain_first_failure(report);
            all_passed = false;
        } else {
            auto worker = resolved.value().spec.worker;
            worker.init_timeout = options.health_timeout;
            worker.control_timeout = options.health_timeout;
            worker.run_timeout = std::chrono::milliseconds(fault.timeout_ms);
            worker.max_stdout_bytes = options.max_stdout_bytes;
            worker.max_stderr_bytes = options.max_stderr_bytes;
            worker.max_message_bytes = std::min(options.max_message_bytes, fault.max_message_bytes);

            process::ProcessRunResult fault_result;
            {
                auto lease = pool.acquire(resolved.value().spec.pool_key, worker);
                if (lease.is_error()) {
                    fault_result.status = lease.status();
                } else {
                    process::ProcessRunRequest request;
                    request.request_id = "certification-fault-" + fault.id;
                    request.run_id = "certification-fault-" + fault.id;
                    request.node_id = "apkg-certification";
                    auto payload = fault.resolved_payload();
                    if (!payload.ok()) {
                        check(report, prefix + ".payload", "fault", false,
                              "invalid declared fault payload", payload.status());
                        retain_first_failure(report);
                        return false;
                    }
                    request.payload = std::move(payload).value();
                    request.timeout = std::chrono::milliseconds(fault.timeout_ms);
                    fault_result = lease.value().run(request);
                }
            }
            expected_failure = !fault_result.ok() && fault_result.worker_destroyed;
            check(
                report, prefix + ".expected_failure", "fault", expected_failure,
                expected_failure
                    ? std::string(to_string(fault.kind)) + " produced a bounded structured failure"
                    : std::string(to_string(fault.kind)) + " did not destroy the failing worker",
                error(ErrorCode::kPluginError, "declared certification fault did not fail safely"));
            if (!expected_failure) {
                retain_first_failure(report);
                all_passed = false;
            }

            const auto post_fault_pool = pool.stats();
            const auto post_fault_shared = shared_store.stats();
            const bool post_fault_quiescent =
                pool_and_store_quiescent(post_fault_pool, post_fault_shared);
            check(report, prefix + ".post_fault_quiescent", "resource", post_fault_quiescent,
                  post_fault_quiescent ? "failed worker resources drained before recovery"
                                       : "failed worker retained resources",
                  error(ErrorCode::kResourceExhausted, "fault case did not drain before recovery"));
            if (!post_fault_quiescent) {
                retain_first_failure(report);
                all_passed = false;
            }

            bool healthy_recovery = false;
            auto recovery_status = error(ErrorCode::kPluginError,
                                         "recovery skipped because fault isolation did not pass");
            if (expected_failure && post_fault_quiescent) {
                auto lease = pool.acquire(resolved.value().spec.pool_key, worker);
                if (lease.ok()) {
                    process::ProcessRunRequest request;
                    request.request_id = "certification-recovery-" + fault.id;
                    request.run_id = "certification-recovery-" + fault.id;
                    request.node_id = "apkg-certification";
                    auto payload = fixture.resolved_healthy_payload();
                    if (!payload.ok()) {
                        check(report, prefix + ".healthy_payload", "fault", false,
                              "invalid declared healthy payload", payload.status());
                        retain_first_failure(report);
                        return false;
                    }
                    request.payload = std::move(payload).value();
                    // The healthy fixture performs a model computation, not a
                    // handshake. Use its resolved run budget, independently of
                    // the deliberately short injected-fault and health budgets.
                    request.timeout = resolved.value().spec.worker.run_timeout;
                    report.facts[prefix + ".recovery_run_timeout_ms"] =
                        std::to_string(request.timeout.count());
                    const auto healthy = lease.value().run(request);
                    healthy_recovery = healthy.ok();
                    recovery_status = healthy.status;
                } else {
                    recovery_status = lease.status();
                }
            }
            check(report, prefix + ".healthy_recovery", "fault", healthy_recovery,
                  healthy_recovery ? "fresh worker completed the immediate healthy request"
                                   : "healthy request failed after the declared fault",
                  recovery_status);
            if (!healthy_recovery) {
                retain_first_failure(report);
                all_passed = false;
            }
        }

        pool.shutdown();
        shared_store.shutdown();
        const auto final_pool = pool.stats();
        const auto final_shared = shared_store.stats();
        update_resource_summary(report, final_pool, final_shared);
        const bool final_quiescent = pool_and_store_quiescent(final_pool, final_shared);
        check(report, prefix + ".final_quiescent", "resource", final_quiescent,
              final_quiescent ? "fault case resources fully drained"
                              : "fault case resources remain after shutdown",
              error(ErrorCode::kResourceExhausted, "fault case did not reach final quiescence"));
        if (!final_quiescent) {
            retain_first_failure(report);
            all_passed = false;
        }
    }

    check(report, "fault.matrix", "fault", all_passed,
          all_passed ? "all candidate-declared fault cases passed"
                     : "one or more declared fault cases failed",
          error(ErrorCode::kPluginError, "candidate-declared certification fault matrix failed"));
    if (!all_passed) retain_first_failure(report);
    return all_passed;
}

Json status_json(const Status& status) {
    return {{"code", std::string(openocean::to_string(status.code()))},
            {"message", status.message()},
            {"field_path", status.field_path()},
            {"suggestion", status.suggestion()}};
}
}  // namespace

std::string_view to_string(ApkgValidationProfile profile) noexcept {
    switch (profile) {
        case ApkgValidationProfile::kStatic:
            return "static";
        case ApkgValidationProfile::kInstall:
            return "install";
        case ApkgValidationProfile::kHealth:
            return "health";
        case ApkgValidationProfile::kSmoke:
            return "smoke";
        case ApkgValidationProfile::kFault:
            return "fault";
        case ApkgValidationProfile::kResource:
            return "resource";
        case ApkgValidationProfile::kFull:
            return "full";
    }
    return "unknown";
}

Result<ApkgValidationProfile> parse_apkg_validation_profile(std::string_view text) {
    for (const auto profile : {ApkgValidationProfile::kStatic, ApkgValidationProfile::kInstall,
                               ApkgValidationProfile::kHealth, ApkgValidationProfile::kSmoke,
                               ApkgValidationProfile::kFault, ApkgValidationProfile::kResource,
                               ApkgValidationProfile::kFull}) {
        if (text == to_string(profile)) return Result<ApkgValidationProfile>::Ok(profile);
    }
    return Result<ApkgValidationProfile>::Error(
        ErrorCode::kInvalidArgument, "unknown APKG validation profile: " + std::string(text));
}

bool ApkgValidationResourceSummary::quiescent() const noexcept {
    return final_active_leases == 0 && final_active_workers == 0 && final_shared_allocations == 0 &&
           final_shared_bytes == 0;
}

bool ApkgValidationReport::ok() const noexcept {
    return status.ok() && !checks.empty() &&
           std::all_of(checks.begin(), checks.end(),
                       [](const auto& item) { return item.passed; }) &&
           (!cleanup.attempted || cleanup.succeeded);
}

ApkgValidationReport ApkgValidator::validate(const ApkgValidationOptions& options) const {
    ApkgValidationReport report;
    report.profile = options.profile;
    report.package_root = normalized(options.package_root);
    report.isolation_root = normalized(options.isolation_root);

    const auto inspect_started = Clock::now();
    auto inspected = inspect_apkg_package(options.package_root);
    if (inspected.is_error()) {
        report.status = inspected.status();
        check(report, "static.package.inspect", "static", false, report.status.message(),
              report.status, inspect_started);
        return report;
    }
    auto package = std::move(inspected.value());
    report.plugin_id = package.manifest.plugin_id;
    report.plugin_version = package.manifest.version;
    report.abi_version = package.manifest.abi_version;
    report.package_digest = package.package_digest;
    check(report, "static.package.inspect", "static", true,
          "package digest and file inventory verified", Status::Ok(), inspect_started);
    if (!static_checks(report, package)) {
        report.status = error(ErrorCode::kPluginError, "static APKG certification failed");
        return report;
    }
    if (!needs_install(options.profile)) return report;

    if (options.isolation_root.empty()) {
        report.status =
            error(ErrorCode::kInvalidArgument, "dynamic profiles require an isolation root");
        check(report, "isolation.boundary", "isolation", false, {}, report.status);
        return report;
    }
    if (!options.forbidden_plugin_store_root.empty() &&
        (inside(options.isolation_root, options.forbidden_plugin_store_root) ||
         inside(options.forbidden_plugin_store_root, options.isolation_root))) {
        report.status =
            error(ErrorCode::kPermissionDenied, "isolation root overlaps the formal plugin store");
        check(report, "isolation.boundary", "isolation", false, "formal plugin store overlap",
              report.status);
        return report;
    }
    check(report, "isolation.boundary", "isolation", true, "disjoint roots");

    std::error_code ec;
    fs::create_directories(options.isolation_root, ec);
    if (ec) {
        report.status = error(ErrorCode::kIoError, "cannot create isolation root: " + ec.message());
        check(report, "install.isolated_store", "install", false, {}, report.status);
        return report;
    }
    const auto store_root = options.isolation_root / "plugin_store";
    PluginInstallOptions install_options;
    install_options.plugin_store_root = store_root;
    auto installed = install_apkg_package(options.package_root, install_options);
    if (installed.is_error()) {
        report.status = installed.status();
        check(report, "install.isolated_store", "install", false, report.status.message(),
              report.status);
    } else {
        check(report, "install.isolated_store", "install", true,
              installed.value().install_root.generic_string());
        auto entries = list_installed_plugins(store_root);
        const bool readback = entries.ok() && entries.value().size() == 1 &&
                              entries.value().front().plugin_id == report.plugin_id &&
                              entries.value().front().plugin_version == report.plugin_version &&
                              entries.value().front().package_digest == report.package_digest;
        check(report, "install.registry_readback", "install", readback,
              readback ? "registry matches candidate" : "registry mismatch",
              error(ErrorCode::kPluginError, "isolated registry readback failed"));
        if (!readback) report.status = report.checks.back().status;
    }

    if (report.status.ok() && needs_health(options.profile)) {
        artifact::SharedArtifactBudget budget{options.shared_artifact_budget_bytes,
                                              options.shared_artifact_budget_bytes,
                                              options.shared_artifact_budget_bytes};
        artifact::SharedArtifactStore shared_store(budget, 1);
        process::ProcessPoolPolicy policy;
        policy.max_workers = 1;
        policy.lease_timeout = options.health_timeout;
        process::ProcessPoolManager pool(policy);
        RuntimeResolveOptions resolve_options{store_root,
                                              report.plugin_id,
                                              report.plugin_version,
                                              options.isolation_root / "process",
                                              &shared_store,
                                              {}};
        auto resolved = resolve_process_worker_runtime(resolve_options);
        if (resolved.is_error()) {
            report.status = resolved.status();
            check(report, "health.runtime_resolve", "health", false, report.status.message(),
                  report.status);
        } else {
            check(report, "health.runtime_resolve", "health", true,
                  resolved.value().spec.worker.executable.generic_string());
            auto worker = resolved.value().spec.worker;
            worker.init_timeout = options.health_timeout;
            worker.control_timeout = options.health_timeout;
            worker.max_stdout_bytes = options.max_stdout_bytes;
            worker.max_stderr_bytes = options.max_stderr_bytes;
            worker.max_message_bytes = options.max_message_bytes;
            {
                auto lease = pool.acquire(resolved.value().spec.pool_key, worker);
                if (lease.is_error()) {
                    report.status = lease.status();
                    check(report, "health.worker_handshake", "health", false,
                          report.status.message(), report.status);
                } else {
                    check(report, "health.worker_handshake", "health", true,
                          "worker acquire completed init and health handshake");
                }
            }
        }
        report.resources.peak_active_leases = pool.stats().peak_active_leases;
        report.resources.peak_shared_bytes = shared_store.stats().peak_bytes;
        pool.shutdown();
        shared_store.shutdown();
        const auto pool_stats = pool.stats();
        const auto shared_stats = shared_store.stats();
        report.resources.final_active_leases = pool_stats.active_leases;
        report.resources.final_active_workers = pool_stats.active_workers;
        report.resources.final_shared_allocations = shared_stats.active_allocations;
        report.resources.final_shared_bytes = shared_stats.total_bytes;
        check(report, "resource.quiescent", "resource", report.resources.quiescent(),
              report.resources.quiescent() ? "all resources drained" : "resources remain",
              error(ErrorCode::kResourceExhausted, "certification did not quiesce"));
        if (!report.resources.quiescent() && report.status.ok()) {
            report.status = report.checks.back().status;
        }
    }

    if (report.status.ok() && needs_smoke(options.profile)) {
        const auto smoke_started = Clock::now();
        const auto snapshot_path =
            options.isolation_root / "snapshots" / "certification-smoke.snapshot.json";
        app::EngineConfig config;
        config.workspace_root = options.isolation_root / "workspace";
        config.plugin_store_root = store_root;
        config.cache_root = options.isolation_root / "cache";
        config.snapshot_root = snapshot_path.parent_path();
        config.report_root = options.isolation_root / "reports";
        config.trace_root = options.isolation_root / "traces";
        config.process_pool_root = options.isolation_root / "engine_process";
        config.shared_artifact_budget_bytes = options.shared_artifact_budget_bytes;
        config.max_concurrent_runs = 1;
        config.process_max_workers = 1;
        {
            app::OpenOceanEngine engine(std::move(config));
            auto sample = engine.load_installed_sample(report.plugin_id, report.plugin_version);
            if (sample.is_error()) {
                report.status = sample.status();
                check(report, "smoke.runner", "smoke", false, report.status.message(),
                      report.status, smoke_started);
            } else {
                const std::string session_id = "apkg-certification";
                auto session = engine.create_session(session_id);
                if (session.is_error()) {
                    report.status = session.status();
                    check(report, "smoke.runner", "smoke", false, report.status.message(),
                          report.status, smoke_started);
                } else {
                    auto set_document = engine.set_blueprint_document_json(
                        session_id, sample.value().blueprint_document_json);
                    if (!set_document.ok()) {
                        report.status = set_document;
                        check(report, "smoke.runner", "smoke", false, report.status.message(),
                              report.status, smoke_started);
                    } else {
                        app::RunOptions run_options;
                        run_options.run_id = "certification-smoke";
                        run_options.workflow_name = "APKG certification smoke";
                        run_options.cache_root = options.isolation_root / "cache";
                        run_options.snapshot_path = snapshot_path;
                        auto run = engine.run_blocking(session_id, std::move(run_options));
                        if (run.is_error() || !run.value().ok()) {
                            report.status =
                                run.is_error()
                                    ? run.status()
                                    : error(ErrorCode::kPluginError,
                                            "Runner smoke completed with a failed status");
                            check(report, "smoke.runner", "smoke", false, report.status.message(),
                                  report.status, smoke_started);
                        } else {
                            provenance::ProvenanceWriter reader;
                            auto snapshot = reader.read_json(snapshot_path);
                            bool valid_snapshot =
                                snapshot.ok() &&
                                snapshot.value().metadata.run_id == "certification-smoke" &&
                                snapshot.value().metadata.outcome ==
                                    provenance::RunOutcome::kSucceeded;
                            bool plugin_facts_match = false;
                            if (valid_snapshot) {
                                for (const auto& node : snapshot.value().nodes) {
                                    const auto plugin_id =
                                        node.attributes.find("process.worker.plugin_id");
                                    const auto plugin_version =
                                        node.attributes.find("process.worker.plugin_version");
                                    const auto abi_version =
                                        node.attributes.find("process.worker.abi_version");
                                    const auto package_digest =
                                        node.attributes.find("package.digest");
                                    if (node.plugin_id == report.plugin_id &&
                                        plugin_id != node.attributes.end() &&
                                        plugin_id->second == report.plugin_id &&
                                        plugin_version != node.attributes.end() &&
                                        plugin_version->second == report.plugin_version &&
                                        abi_version != node.attributes.end() &&
                                        abi_version->second == report.abi_version &&
                                        package_digest != node.attributes.end() &&
                                        package_digest->second == report.package_digest) {
                                        plugin_facts_match = true;
                                        break;
                                    }
                                }
                            }
                            valid_snapshot = valid_snapshot && plugin_facts_match;
                            if (valid_snapshot) {
                                const auto digest =
                                    snapshot.value().attributes.find("blueprint.content_digest");
                                report.facts["smoke.snapshot_digest"] =
                                    digest == snapshot.value().attributes.end()
                                        ? report.package_digest
                                        : digest->second;
                            }
                            check(report, "smoke.runner", "smoke", valid_snapshot,
                                  valid_snapshot ? "Runner produced a successful RunSnapshot"
                                                 : "Runner snapshot is missing or inconsistent",
                                  error(ErrorCode::kPluginError,
                                        "Runner smoke snapshot verification failed"),
                                  smoke_started);
                            if (!valid_snapshot) report.status = report.checks.back().status;
                        }
                    }
                }
            }
            const auto resources = engine.resource_status();
            report.resources.final_active_leases =
                resources.current.observation.active_worker_leases;
            report.resources.final_active_workers =
                resources.current.observation.active_process_workers;
            report.resources.final_shared_allocations =
                resources.current.observation.shared_allocations;
            report.resources.final_shared_bytes = resources.current.observation.shared_bytes;
        }
        check(
            report, "smoke.resource_quiescent", "resource", report.resources.quiescent(),
            report.resources.quiescent() ? "Engine smoke resources drained"
                                         : "Engine smoke resources remain",
            error(ErrorCode::kResourceExhausted, "Runner smoke did not reach resource quiescence"));
        if (!report.resources.quiescent() && report.status.ok()) {
            report.status = report.checks.back().status;
        }
    }
    if (report.status.ok() && needs_fault(options.profile)) {
        (void)run_fault_matrix(report, options, package, store_root);
    }
    if (options.profile == ApkgValidationProfile::kFull) {
        const bool quiescent = report.resources.quiescent();
        check(report, "resource.full_quiescent", "resource", quiescent,
              quiescent ? "full profile resources drained" : "full profile resources remain",
              error(ErrorCode::kResourceExhausted,
                    "full certification profile did not reach quiescence"));
        if (!quiescent) retain_first_failure(report);
    }
    if (options.cleanup_isolation_root) {
        report.cleanup.attempted = true;
        fs::remove_all(options.isolation_root, ec);
        report.cleanup.succeeded = !ec && !fs::exists(options.isolation_root);
        report.cleanup.detail = report.cleanup.succeeded ? "isolated root removed" : ec.message();
        if (!report.cleanup.succeeded && report.status.ok()) {
            report.status = error(ErrorCode::kIoError, "failed to clean isolation root");
        }
    }
    return report;
}

nlohmann::ordered_json apkg_validation_report_to_json(const ApkgValidationReport& report) {
    Json checks = Json::array();
    for (const auto& item : report.checks) {
        checks.push_back({{"id", item.id},
                          {"phase", item.phase},
                          {"passed", item.passed},
                          {"duration_us", item.duration_us},
                          {"detail", item.detail},
                          {"status", status_json(item.status)}});
    }
    Json result = {{"format", report.format},
                   {"format_version", report.format_version},
                   {"ok", report.ok()},
                   {"profile", std::string(to_string(report.profile))},
                   {"package_root", report.package_root.generic_string()},
                   {"isolation_root", report.isolation_root.generic_string()},
                   {"plugin_id", report.plugin_id},
                   {"plugin_version", report.plugin_version},
                   {"abi_version", report.abi_version},
                   {"package_digest", report.package_digest},
                   {"facts", report.facts},
                   {"checks", std::move(checks)},
                   {"resources",
                    {{"peak_active_leases", report.resources.peak_active_leases},
                     {"peak_shared_bytes", report.resources.peak_shared_bytes},
                     {"final_active_leases", report.resources.final_active_leases},
                     {"final_active_workers", report.resources.final_active_workers},
                     {"final_shared_allocations", report.resources.final_shared_allocations},
                     {"final_shared_bytes", report.resources.final_shared_bytes},
                     {"quiescent", report.resources.quiescent()}}},
                   {"cleanup",
                    {{"attempted", report.cleanup.attempted},
                     {"succeeded", report.cleanup.succeeded},
                     {"detail", report.cleanup.detail}}},
                   {"status", status_json(report.status)}};
    // Worker and operating-system diagnostics are untrusted byte streams. The
    // certification report must remain serializable even when they contain an
    // invalid UTF-8 sequence; nlohmann's replacement handler emits U+FFFD.
    return io::parse_json_or_throw(result.dump(-1, ' ', false, Json::error_handler_t::replace));
}
}  // namespace openocean::plugin
