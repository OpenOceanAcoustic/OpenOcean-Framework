#include <algorithm>
#include <chrono>
#include <filesystem>
#include <functional>
#include <limits>
#include <map>
#include <nlohmann/json.hpp>
#include <set>
#include <system_error>
#include <utility>

#include "openocean/contracts/identifiers.hpp"
#include "openocean/io/json.hpp"
#include "openocean/io/path_encoding.hpp"
#include "openocean/plugin/contract_package.hpp"
#include "openocean/plugin/sdk.hpp"
#include "openocean/wire/stable_abi.hpp"
#include "sdk_codegen.hpp"
#include "sdk_diagnostics.hpp"
#include "sdk_files.hpp"
#include "sdk_store_write_lock.hpp"

namespace openocean::plugin {
using PackageKey = contracts::PackageVersionKey;
using OrderedJson = nlohmann::ordered_json;
namespace sdk_detail {}
using namespace sdk_detail;

namespace sdk_detail {
[[nodiscard]] Result<OrderedJson> read_plugin_registry(const std::filesystem::path& store_root);
Result<RemovedPluginPackage> uninstall_apkg_package_under_write_lock(
    std::string_view plugin_id, std::string_view plugin_version,
    const PluginInstallOptions& options, const PluginStoreWriteGuard& writer);

Status append_rollback_failure(Status primary, const Status& rollback) {
    if (rollback.ok()) return primary;
    return sdk_status(
        primary.code(), primary.message() + "; rollback failed: " + rollback.message(),
        primary.field_path(),
        "Preserve the plugin store and repair the reported rollback resource before retrying.");
}

[[nodiscard]] const GeneratedFile* package_file(const ApkgPackage& package, std::string_view path);

Result<InstalledPluginPackage> install_single_apkg_package(
    const std::filesystem::path& package_root, const PluginInstallOptions& options,
    const PluginStoreWriteGuard&) {
    if (options.plugin_store_root.empty()) {
        return Result<InstalledPluginPackage>::Error(sdk_status(
            ErrorCode::kInvalidArgument, "plugin store root is required", "plugin_store_root",
            "Pass a writable plugin store root for SDK installation."));
    }

    std::error_code ec;
    const auto plugin_store_root =
        std::filesystem::absolute(options.plugin_store_root, ec).lexically_normal();
    if (ec || plugin_store_root.empty()) {
        return Result<InstalledPluginPackage>::Error(
            sdk_status(ErrorCode::kInvalidArgument,
                       "plugin store root could not be resolved to an absolute path",
                       "plugin_store_root", "Pass a valid local plugin store path."));
    }

    auto inspected = inspect_apkg_package(package_root);
    if (inspected.is_error()) return Result<InstalledPluginPackage>::Error(inspected.status());
    auto package = std::move(inspected).value();

    const auto plugin_dir = safe_token(package.manifest.plugin_id);
    const auto version_dir = safe_token(package.manifest.version);
    const auto install_root = plugin_store_root / plugin_dir / version_dir;

    const bool replacing = std::filesystem::exists(install_root, ec) && !ec;
    if (replacing) {
        if (options.mode == PluginInstallMode::kRejectExisting) {
            return Result<InstalledPluginPackage>::Error(
                sdk_status(ErrorCode::kPluginVersionMismatch,
                           "plugin package version is already installed", "plugin_id",
                           "Install a different plugin version or explicitly choose replacement "
                           "outside SDK v1 defaults."));
        }
    }

    // Descriptor publication is a separate immutable catalog transaction. A later plugin
    // failure may leave reusable descriptors installed, but never changes an old identity.
    if (const auto* spec_file = package_file(package, "package-spec.json")) {
        auto package_spec = plugin_package_spec_from_json(spec_file->content);
        if (!package_spec.ok()) return Result<InstalledPluginPackage>::Error(package_spec.status());
        std::set<std::string> unique_descriptors;
        for (const auto& payload : package_spec.value().plugin.spec.payloads)
            unique_descriptors.insert(payload.contract_package_closure.begin(),
                                      payload.contract_package_closure.end());
        if (!unique_descriptors.empty()) {
            auto installed_contracts = install_contract_packages(
                plugin_store_root,
                std::vector<std::string>(unique_descriptors.begin(), unique_descriptors.end()));
            if (!installed_contracts.ok())
                return Result<InstalledPluginPackage>::Error(installed_contracts.status());
        }
    }

    const auto staging_parent = plugin_store_root / ".staging";
    const auto transaction_token =
        std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
    const auto staging_root = staging_parent / ("i-" + transaction_token);
    std::filesystem::create_directories(staging_root, ec);
    if (ec) {
        return Result<InstalledPluginPackage>::Error(
            sdk_status(ErrorCode::kIoError, "failed to create isolated plugin staging root",
                       io::path_to_utf8(staging_root), "Choose a writable plugin store root."));
    }

    for (const auto& file : package.files) {
        if (unsafe_relative_path(file.relative_path)) {
            std::filesystem::remove_all(staging_root, ec);
            return Result<InstalledPluginPackage>::Error(sdk_status(
                ErrorCode::kInvalidArgument, "SDK package contains unsafe install path",
                rel_string(file.relative_path), "Rebuild the package with safe relative paths."));
        }
        auto status = write_generated_file(staging_root, file);
        if (!status.ok()) {
            std::filesystem::remove_all(staging_root, ec);
            return Result<InstalledPluginPackage>::Error(std::move(status));
        }
    }

    const auto registry_path = plugin_store_root / "registry.json";
    auto parsed_registry = read_plugin_registry(plugin_store_root);
    if (!parsed_registry.ok()) {
        std::filesystem::remove_all(staging_root, ec);
        return Result<InstalledPluginPackage>::Error(parsed_registry.status());
    }
    auto registry = std::move(parsed_registry).value();
    auto registry_text = read_text_file(registry_path, "registry.json");

    OrderedJson package_metadata = OrderedJson::object();
    const auto metadata_file = std::find_if(
        package.files.begin(), package.files.end(),
        [](const GeneratedFile& file) { return rel_string(file.relative_path) == "package.json"; });
    if (metadata_file != package.files.end()) {
        auto parsed_metadata = io::parse_json(metadata_file->content);
        if (!parsed_metadata.ok() || !parsed_metadata.value().is_object()) {
            std::filesystem::remove_all(staging_root, ec);
            return Result<InstalledPluginPackage>::Error(
                parsed_metadata.ok()
                    ? sdk_status(ErrorCode::kParseError, "package metadata must be an object",
                                 "package.json", "Repair package metadata.")
                    : parsed_metadata.status());
        }
        package_metadata = std::move(parsed_metadata).value();
    }

    OrderedJson retained_packages = OrderedJson::array();
    bool registry_match_found = false;
    for (const auto& entry : registry["packages"]) {
        const bool matches = entry.is_object() &&
                             entry.value("plugin_id", "") == package.manifest.plugin_id &&
                             entry.value("plugin_version", "") == package.manifest.version;
        registry_match_found = registry_match_found || matches;
        if (matches && options.mode == PluginInstallMode::kRejectExisting) {
            return Result<InstalledPluginPackage>::Error(
                sdk_status(ErrorCode::kPluginVersionMismatch,
                           "plugin package version is already registered", "registry.json.packages",
                           "Install a different plugin version or use a clean plugin store."));
        }
        if (matches && options.mode == PluginInstallMode::kEnsureExisting) {
            std::filesystem::remove_all(staging_root, ec);
            if (!replacing || entry.value("package_digest", "") != package.package_digest) {
                return Result<InstalledPluginPackage>::Error(sdk_status(
                    ErrorCode::kPluginVersionMismatch,
                    "installed plugin identity does not match the immutable package digest",
                    "registry.json.packages",
                    "Use a new plugin version or repair the plugin store explicitly."));
            }
            InstalledPluginPackage installed;
            installed.install_root = install_root;
            installed.manifest = package.manifest;
            installed.package_digest = package.package_digest;
            installed.generation = entry.value("generation", std::uint64_t{0});
            installed.already_installed = true;
            return Result<InstalledPluginPackage>::Ok(std::move(installed));
        }
        if (!matches) retained_packages.push_back(entry);
    }
    if (options.mode == PluginInstallMode::kEnsureExisting && replacing && !registry_match_found) {
        std::filesystem::remove_all(staging_root, ec);
        return Result<InstalledPluginPackage>::Error(
            sdk_status(ErrorCode::kCacheCorrupt,
                       "plugin install directory exists without a matching registry entry",
                       io::path_to_utf8(install_root),
                       "Repair the plugin store before ensuring bundled packages."));
    }
    registry["packages"] = std::move(retained_packages);
    const auto previous_generation = registry.value("generation", std::uint64_t{0});
    if (previous_generation == std::numeric_limits<std::uint64_t>::max()) {
        std::filesystem::remove_all(staging_root, ec);
        return Result<InstalledPluginPackage>::Error(
            sdk_status(ErrorCode::kResourceExhausted, "plugin store generation is exhausted",
                       "registry.json.generation",
                       "Create a new plugin store and reinstall validated packages."));
    }
    const auto store_generation = previous_generation + 1U;
    registry["generation"] = store_generation;

    std::filesystem::create_directories(install_root.parent_path(), ec);
    const auto backup_root = staging_parent / ("b-" + transaction_token);
    if (replacing) {
        std::filesystem::remove_all(backup_root, ec);
        ec.clear();
        std::filesystem::rename(install_root, backup_root, ec);
        if (ec) {
            std::filesystem::remove_all(staging_root, ec);
            return Result<InstalledPluginPackage>::Error(sdk_status(
                ErrorCode::kIoError, "failed to stage existing plugin replacement",
                io::path_to_utf8(install_root), "Close plugin files and retry installation."));
        }
    }
    std::filesystem::rename(staging_root, install_root, ec);
    if (ec) {
        if (replacing) {
            std::error_code restore_ec;
            std::filesystem::rename(backup_root, install_root, restore_ec);
        }
        std::filesystem::remove_all(staging_root, ec);
        return Result<InstalledPluginPackage>::Error(sdk_status(
            ErrorCode::kIoError, "failed to atomically publish plugin package",
            io::path_to_utf8(install_root), "Verify plugin store permissions and retry."));
    }
    const auto rollback_install = [&]() -> Status {
        std::error_code rollback_ec;
        std::filesystem::remove_all(install_root, rollback_ec);
        if (rollback_ec)
            return sdk_status(ErrorCode::kIoError, rollback_ec.message(),
                              io::path_to_utf8(install_root),
                              "Remove only this transaction's published package.");
        if (replacing) {
            std::filesystem::rename(backup_root, install_root, rollback_ec);
            if (rollback_ec)
                return sdk_status(ErrorCode::kIoError, rollback_ec.message(),
                                  io::path_to_utf8(backup_root),
                                  "Restore the retained package backup.");
        }
        // The shared staging parent can contain another transaction's resources.
        std::filesystem::remove(staging_parent, rollback_ec);
        return Status::Ok();
    };
    const auto rollback_registry = [&]() -> Status {
        if (registry_text.ok()) return write_text_file(registry_path, registry_text.value());
        std::error_code rollback_ec;
        std::filesystem::remove(registry_path, rollback_ec);
        if (rollback_ec)
            return sdk_status(ErrorCode::kIoError, rollback_ec.message(),
                              io::path_to_utf8(registry_path),
                              "Restore the original absent registry.");
        return Status::Ok();
    };
    const auto rollback_transaction = [&](Status failure) {
        failure = append_rollback_failure(std::move(failure), rollback_registry());
        return append_rollback_failure(std::move(failure), rollback_install());
    };

    OrderedJson registry_entry{
        {"plugin_id", package.manifest.plugin_id},
        {"plugin_version", package.manifest.version},
        {"abi_version", package.manifest.abi_version},
        {"install_root", io::path_to_utf8(install_root)},
        {"package_digest", package.package_digest},
        {"generation", store_generation},
    };
    registry_entry["stable_abi_version"] =
        package_metadata.value("stable_abi_version", std::string(wire::kStableAbiVersion));
    registry_entry["payload_encoding"] =
        package_metadata.value("payload_encoding", std::string(wire::kStablePayloadEncoding));
    registry_entry["interfaces"] =
        package_metadata.contains("interfaces") && package_metadata["interfaces"].is_array()
            ? package_metadata["interfaces"]
            : OrderedJson::array();
    registry_entry["sdk_log"] =
        package_metadata.contains("sdk_log") && package_metadata["sdk_log"].is_object()
            ? package_metadata["sdk_log"]
            : sdk_log_options_json({});
    registry["packages"].push_back(std::move(registry_entry));

    auto status = write_text_file(registry_path, registry.dump());
    if (!status.ok()) {
        return Result<InstalledPluginPackage>::Error(rollback_transaction(std::move(status)));
    }

    std::uint64_t generation = store_generation;
    if (options.hot_reload != nullptr) {
        std::vector<PluginManifest> manifests;
        for (const auto& entry : registry["packages"]) {
            if (!entry.is_object()) continue;
            const auto root = io::path_from_utf8(entry.value("install_root", std::string{}));
            auto text = read_text_file(root / "manifest.json", "registry.json.packages.manifest");
            if (text.is_error())
                return Result<InstalledPluginPackage>::Error(rollback_transaction(text.status()));
            auto manifest = PluginManifest::parse_json(text.value());
            if (!manifest.ok())
                return Result<InstalledPluginPackage>::Error(
                    rollback_transaction(manifest.status()));
            manifests.push_back(std::move(manifest).value());
        }
        if (!manifests.empty()) {
            auto installed_generation =
                options.hot_reload->install_generation(std::move(manifests));
            if (installed_generation.is_error()) {
                return Result<InstalledPluginPackage>::Error(
                    rollback_transaction(installed_generation.status()));
            }
            if (installed_generation.value() != store_generation) {
                return Result<InstalledPluginPackage>::Error(rollback_transaction(sdk_status(
                    ErrorCode::kPluginVersionMismatch,
                    "plugin store and hot reload generations diverged", "registry.json.generation",
                    "Reopen the Engine against a clean plugin store.")));
            }
        }
    }

    std::filesystem::remove_all(backup_root, ec);
    std::filesystem::remove(staging_parent, ec);

    InstalledPluginPackage installed;
    installed.install_root = install_root;
    installed.manifest = std::move(package.manifest);
    installed.package_digest = std::move(package.package_digest);
    installed.generation = generation;
    return Result<InstalledPluginPackage>::Ok(std::move(installed));
}
struct CompositeInstallCandidate {
    ApkgPackage package;
    std::filesystem::path source_path;
    bool is_root = false;
};
[[nodiscard]] PackageKey package_identity(std::string_view plugin_id, std::string_view version) {
    return {contracts::PackageId(std::string(plugin_id)),
            contracts::PluginVersion(std::string(version))};
}
[[nodiscard]] const GeneratedFile* package_file(const ApkgPackage& package, std::string_view path) {
    const auto it = std::find_if(
        package.files.begin(), package.files.end(),
        [&](const GeneratedFile& file) { return rel_string(file.relative_path) == path; });
    return it == package.files.end() ? nullptr : &(*it);
}
[[nodiscard]] bool package_has_interface_hash(const ApkgPackage& package,
                                              std::string_view interface_hash) {
    const auto* file = package_file(package, "package.json");
    if (file == nullptr) return false;
    auto parsed_metadata = io::parse_json(file->content);
    if (!parsed_metadata.ok()) return false;
    const OrderedJson metadata = std::move(parsed_metadata).value();
    if (!metadata.is_object() || !metadata.contains("interfaces") ||
        !metadata["interfaces"].is_array()) {
        return false;
    }
    return std::any_of(metadata["interfaces"].begin(), metadata["interfaces"].end(),
                       [&](const OrderedJson& entry) {
                           return entry.is_object() &&
                                  entry.value("interface_hash", "") == interface_hash;
                       });
}
[[nodiscard]] Result<OrderedJson> read_plugin_registry(const std::filesystem::path& store_root) {
    const auto registry_path = store_root / "registry.json";
    std::error_code ec;
    const bool exists = std::filesystem::exists(registry_path, ec);
    if (ec)
        return Result<OrderedJson>::Error(
            sdk_status(ErrorCode::kIoError, "cannot inspect plugin registry: " + ec.message(),
                       io::path_to_utf8(registry_path),
                       "Restore registry access before installing packages."));
    if (!exists) {
        OrderedJson empty{
            {"format", "openocean.plugin_store.v1"},
            {"generation", 0U},
            {"packages", OrderedJson::array()},
        };
        return Result<OrderedJson>::Ok(std::move(empty));
    }
    auto text = read_text_file(registry_path, "registry.json");
    if (text.is_error()) return Result<OrderedJson>::Error(text.status());
    auto parsed_registry = io::parse_json(text.value());
    if (!parsed_registry.ok())
        return Result<OrderedJson>::Error(
            sdk_status(ErrorCode::kCacheCorrupt, "plugin store registry is malformed",
                       "registry.json", "Repair the registry before installing packages."));
    OrderedJson registry = std::move(parsed_registry).value();
    if (!registry.is_object() || registry.value("format", "") != "openocean.plugin_store.v1" ||
        !registry.contains("packages") || !registry["packages"].is_array()) {
        return Result<OrderedJson>::Error(
            sdk_status(ErrorCode::kCacheCorrupt, "plugin store registry is malformed",
                       "registry.json", "Repair the registry before installing packages."));
    }
    return Result<OrderedJson>::Ok(std::move(registry));
}
[[nodiscard]] const OrderedJson* registry_package(const OrderedJson& registry,
                                                  std::string_view plugin_id,
                                                  std::string_view version) {
    const OrderedJson* match = nullptr;
    for (const auto& entry : registry["packages"]) {
        if (!entry.is_object() || entry.value("plugin_id", "") != plugin_id ||
            entry.value("plugin_version", "") != version) {
            continue;
        }
        if (match != nullptr) return nullptr;
        match = &entry;
    }
    return match;
}
}  // namespace sdk_detail

namespace sdk_detail {
Result<InstalledPluginPackage> install_apkg_package_under_write_lock(
    const std::filesystem::path& package_root, const PluginInstallOptions& options,
    const PluginStoreWriteGuard& writer) {
    if (options.plugin_store_root.empty()) {
        return Result<InstalledPluginPackage>::Error(
            sdk_status(ErrorCode::kInvalidArgument, "plugin store root is required",
                       "plugin_store_root", "Pass a writable plugin store root."));
    }
    std::error_code ec;
    const auto store_root =
        std::filesystem::absolute(options.plugin_store_root, ec).lexically_normal();
    if (ec || store_root.empty()) {
        return Result<InstalledPluginPackage>::Error(
            sdk_status(ErrorCode::kInvalidArgument, "plugin store root is invalid",
                       "plugin_store_root", "Pass a valid local plugin store path."));
    }

    auto root_package = inspect_apkg_package(package_root);
    if (root_package.is_error()) {
        return Result<InstalledPluginPackage>::Error(root_package.status());
    }
    const auto* root_spec_file = package_file(root_package.value(), "package-spec.json");
    const bool has_bundled_dependencies = std::any_of(
        root_package.value().files.begin(), root_package.value().files.end(),
        [](const GeneratedFile& file) { return file.kind == GeneratedFileKind::kBundledPackage; });
    if (root_spec_file == nullptr && !has_bundled_dependencies) {
        return install_single_apkg_package(package_root, options, writer);
    }
    if (root_spec_file != nullptr) {
        auto parsed_root_spec = plugin_package_spec_from_json(root_spec_file->content);
        if (parsed_root_spec.is_error()) {
            return Result<InstalledPluginPackage>::Error(parsed_root_spec.status());
        }
        if (parsed_root_spec.value().execution.kind != PackageExecutionKind::kBlueprintProgram &&
            !has_bundled_dependencies) {
            return install_single_apkg_package(package_root, options, writer);
        }
    }

    const auto transaction_token =
        std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
    const auto extraction_root = std::filesystem::temp_directory_path() /
                                 ("openocean-composite-install-" + transaction_token);
    std::filesystem::create_directories(extraction_root, ec);
    if (ec) {
        return Result<InstalledPluginPackage>::Error(
            sdk_status(ErrorCode::kIoError, "failed to create dependency validation staging root",
                       "plugin_store_root", "Verify temporary directory permissions."));
    }
    const auto cleanup = [&] {
        std::error_code cleanup_ec;
        std::filesystem::remove_all(extraction_root, cleanup_ec);
    };

    std::map<PackageKey, CompositeInstallCandidate> candidates;
    std::vector<PackageKey> discovery_queue;
    CompositeInstallCandidate root_candidate;
    root_candidate.package = std::move(root_package).value();
    root_candidate.source_path = package_root;
    root_candidate.is_root = true;
    const auto root_key = package_identity(root_candidate.package.manifest.plugin_id,
                                           root_candidate.package.manifest.version);
    candidates.emplace(root_key, std::move(root_candidate));
    discovery_queue.push_back(root_key);

    constexpr std::size_t kMaxCompositeInstallPackages = 256U;
    constexpr std::size_t kMaxCompositeInstallDepth = 16U;
    std::size_t queue_index = 0;
    while (queue_index < discovery_queue.size()) {
        const auto key = discovery_queue[queue_index++];
        const auto& candidate = candidates.at(key);
        for (const auto& file : candidate.package.files) {
            if (file.kind != GeneratedFileKind::kBundledPackage) continue;
            if (candidates.size() >= kMaxCompositeInstallPackages) {
                cleanup();
                return Result<InstalledPluginPackage>::Error(
                    sdk_status(ErrorCode::kResourceExhausted,
                               "composite dependency package count exceeds install budget",
                               "dependencies", "Reduce the bundled dependency graph."));
            }
            const auto nested_path =
                extraction_root / ("dependency-" + std::to_string(candidates.size()) + ".apkg");
            auto write_status = write_text_file(nested_path, file.content);
            if (!write_status.ok()) {
                cleanup();
                return Result<InstalledPluginPackage>::Error(std::move(write_status));
            }
            auto nested = inspect_apkg_package(nested_path);
            if (nested.is_error()) {
                cleanup();
                return Result<InstalledPluginPackage>::Error(nested.status());
            }
            const auto nested_key = package_identity(nested.value().manifest.plugin_id,
                                                     nested.value().manifest.version);
            const auto existing = candidates.find(nested_key);
            if (existing != candidates.end()) {
                if (existing->second.package.package_digest != nested.value().package_digest) {
                    cleanup();
                    return Result<InstalledPluginPackage>::Error(sdk_status(
                        ErrorCode::kPluginVersionMismatch,
                        "bundled dependencies contain the same version with different digests",
                        nested_key.diagnostic(),
                        "Bundle one immutable digest for each plugin id and version."));
                }
                continue;
            }
            CompositeInstallCandidate nested_candidate;
            nested_candidate.package = std::move(nested).value();
            nested_candidate.source_path = nested_path;
            candidates.emplace(nested_key, std::move(nested_candidate));
            discovery_queue.push_back(nested_key);
        }
    }

    auto registry_result = read_plugin_registry(store_root);
    if (registry_result.is_error()) {
        cleanup();
        return Result<InstalledPluginPackage>::Error(registry_result.status());
    }
    auto registry = std::move(registry_result).value();

    std::map<PackageKey, int> visit_state;
    std::vector<PackageKey> install_order;
    std::set<PackageKey> referenced_bundles;
    std::function<Status(const PackageKey&, std::size_t)> visit;
    visit = [&](const PackageKey& key, std::size_t depth) -> Status {
        if (depth > kMaxCompositeInstallDepth) {
            return sdk_status(ErrorCode::kResourceExhausted,
                              "composite dependency depth exceeds install budget", key.diagnostic(),
                              "Flatten or split the dependency graph.");
        }
        const auto state = visit_state[key];
        if (state == 1) {
            return sdk_status(ErrorCode::kInvalidArgument,
                              "composite dependency graph contains a cycle", key.diagnostic(),
                              "Remove recursive package dependencies.");
        }
        if (state == 2) return Status::Ok();
        visit_state[key] = 1;

        const auto candidate_it = candidates.find(key);
        if (candidate_it == candidates.end()) {
            return sdk_status(ErrorCode::kPluginNotFound, "dependency candidate is unavailable",
                              key.diagnostic(), "Install or bundle the exact dependency.");
        }
        const auto* candidate_spec_file =
            package_file(candidate_it->second.package, "package-spec.json");
        std::optional<PluginPackageSpec> parsed_candidate_spec;
        if (candidate_spec_file != nullptr) {
            auto spec_result = plugin_package_spec_from_json(candidate_spec_file->content);
            if (spec_result.is_error()) return spec_result.status();
            parsed_candidate_spec = std::move(spec_result).value();
        }
        if (parsed_candidate_spec.has_value() &&
            parsed_candidate_spec->execution.kind == PackageExecutionKind::kBlueprintProgram &&
            parsed_candidate_spec->execution.composite.has_value()) {
            for (const auto& dependency :
                 parsed_candidate_spec->execution.composite->dependencies) {
                const auto dependency_key =
                    package_identity(dependency.plugin_id, dependency.version);
                const auto bundled_it = candidates.find(dependency_key);
                if (bundled_it != candidates.end()) {
                    referenced_bundles.insert(dependency_key);
                    if (bundled_it->second.package.package_digest != dependency.package_digest ||
                        !package_has_interface_hash(bundled_it->second.package,
                                                    dependency.interface_hash)) {
                        return sdk_status(
                            ErrorCode::kPluginVersionMismatch,
                            "bundled dependency does not match the exact lock",
                            dependency_key.diagnostic(),
                            "Rebuild the bundle from the locked package and interface.");
                    }
                    auto status = visit(dependency_key, depth + 1U);
                    if (!status.ok()) return status;
                    continue;
                }

                const auto* installed =
                    registry_package(registry, dependency.plugin_id, dependency.version);
                if (installed == nullptr ||
                    installed->value("package_digest", "") != dependency.package_digest) {
                    return sdk_status(
                        ErrorCode::kPluginNotFound,
                        "locked dependency is neither bundled nor installed",
                        dependency_key.diagnostic(),
                        "Install the exact dependency or rebuild with bundling enabled.");
                }
                bool interface_match = false;
                if (installed->contains("interfaces") && (*installed)["interfaces"].is_array()) {
                    for (const auto& entry : (*installed)["interfaces"]) {
                        interface_match = interface_match ||
                                          (entry.is_object() && entry.value("interface_hash", "") ==
                                                                    dependency.interface_hash);
                    }
                }
                if (!interface_match) {
                    return sdk_status(ErrorCode::kPluginVersionMismatch,
                                      "installed dependency interface hash drifted",
                                      dependency_key.diagnostic(),
                                      "Install the exact locked interface.");
                }
            }
        }
        visit_state[key] = 2;
        install_order.push_back(key);
        return Status::Ok();
    };

    auto dependency_status = visit(root_key, 0U);
    if (!dependency_status.ok()) {
        cleanup();
        return Result<InstalledPluginPackage>::Error(std::move(dependency_status));
    }
    for (const auto& [key, candidate] : candidates) {
        if (!candidate.is_root && referenced_bundles.find(key) == referenced_bundles.end()) {
            cleanup();
            return Result<InstalledPluginPackage>::Error(
                sdk_status(ErrorCode::kInvalidArgument,
                           "composite package contains an unreferenced bundled dependency",
                           key.diagnostic(), "Remove undeclared packages from the bundle."));
        }
    }

    for (const auto& key : install_order) {
        const auto& candidate = candidates.at(key);
        const auto* existing = registry_package(registry, candidate.package.manifest.plugin_id,
                                                candidate.package.manifest.version);
        if (existing != nullptr) {
            if (existing->value("package_digest", "") != candidate.package.package_digest) {
                cleanup();
                return Result<InstalledPluginPackage>::Error(
                    sdk_status(ErrorCode::kPluginVersionMismatch,
                               "installed package identity conflicts with immutable bundle digest",
                               key.diagnostic(),
                               "Install the composite into a clean store or use a new version."));
            }
            if (candidate.is_root) {
                if (options.mode == PluginInstallMode::kEnsureExisting) {
                    InstalledPluginPackage ensured;
                    ensured.install_root =
                        io::path_from_utf8(existing->value("install_root", std::string{}));
                    ensured.manifest = candidate.package.manifest;
                    ensured.package_digest = candidate.package.package_digest;
                    ensured.generation = existing->value("generation", std::uint64_t{0});
                    ensured.already_installed = true;
                    cleanup();
                    return Result<InstalledPluginPackage>::Ok(std::move(ensured));
                }
                cleanup();
                return Result<InstalledPluginPackage>::Error(
                    sdk_status(ErrorCode::kPluginVersionMismatch,
                               "composite root package version is already installed",
                               key.diagnostic(), "Build a new immutable version."));
            }
            continue;
        }
    }

    std::vector<std::pair<std::string, std::string>> newly_installed;
    std::optional<InstalledPluginPackage> installed_root;
    for (const auto& key : install_order) {
        const auto& candidate = candidates.at(key);
        if (registry_package(registry, candidate.package.manifest.plugin_id,
                             candidate.package.manifest.version) != nullptr)
            continue;
        auto installed = install_single_apkg_package(candidate.source_path, options, writer);
        if (installed.is_error()) {
            auto failure = installed.status();
            for (auto it = newly_installed.rbegin(); it != newly_installed.rend(); ++it) {
                auto rollback =
                    uninstall_apkg_package_under_write_lock(it->first, it->second, options, writer);
                if (!rollback.ok())
                    failure = append_rollback_failure(std::move(failure), rollback.status());
            }
            cleanup();
            return Result<InstalledPluginPackage>::Error(std::move(failure));
        }
        newly_installed.emplace_back(installed.value().manifest.plugin_id,
                                     installed.value().manifest.version);
        if (candidate.is_root) installed_root = std::move(installed).value();
        auto refreshed = read_plugin_registry(store_root);
        if (refreshed.is_error()) {
            auto failure = refreshed.status();
            for (auto it = newly_installed.rbegin(); it != newly_installed.rend(); ++it) {
                auto rollback =
                    uninstall_apkg_package_under_write_lock(it->first, it->second, options, writer);
                if (!rollback.ok())
                    failure = append_rollback_failure(std::move(failure), rollback.status());
            }
            cleanup();
            return Result<InstalledPluginPackage>::Error(std::move(failure));
        }
        registry = std::move(refreshed).value();
    }

    cleanup();
    if (!installed_root.has_value()) {
        return Result<InstalledPluginPackage>::Error(
            sdk_status(ErrorCode::kInternal, "composite root package was not published",
                       root_key.diagnostic(), "Retry installation into a clean plugin store."));
    }
    return Result<InstalledPluginPackage>::Ok(std::move(*installed_root));
}

Result<RemovedPluginPackage> uninstall_apkg_package_under_write_lock(
    std::string_view plugin_id, std::string_view plugin_version,
    const PluginInstallOptions& options, const PluginStoreWriteGuard&) {
    if (options.plugin_store_root.empty()) {
        return Result<RemovedPluginPackage>::Error(
            sdk_status(ErrorCode::kInvalidArgument, "plugin store root is required",
                       "plugin_store_root", "Pass the Engine-owned plugin store root."));
    }
    if (plugin_id.empty() || plugin_version.empty() || contains_nul(plugin_id) ||
        contains_nul(plugin_version)) {
        return Result<RemovedPluginPackage>::Error(
            sdk_status(ErrorCode::kInvalidArgument, "plugin identity is invalid", "plugin_id",
                       "Provide a non-empty plugin id and version without NUL bytes."));
    }

    std::error_code ec;
    const auto plugin_store_root =
        std::filesystem::absolute(options.plugin_store_root, ec).lexically_normal();
    if (ec || plugin_store_root.empty()) {
        return Result<RemovedPluginPackage>::Error(
            sdk_status(ErrorCode::kInvalidArgument,
                       "plugin store root could not be resolved to an absolute path",
                       "plugin_store_root", "Pass a valid local plugin store path."));
    }

    const auto registry_path = plugin_store_root / "registry.json";
    auto registry_text = read_text_file(registry_path, "registry.json");
    if (registry_text.is_error()) {
        return Result<RemovedPluginPackage>::Error(registry_text.status());
    }
    auto parsed_registry = io::parse_json(registry_text.value());
    if (!parsed_registry.ok()) return Result<RemovedPluginPackage>::Error(parsed_registry.status());
    OrderedJson registry = std::move(parsed_registry).value();
    if (!registry.is_object() ||
        registry.value("format", std::string{}) != "openocean.plugin_store.v1" ||
        !registry.contains("packages") || !registry["packages"].is_array()) {
        return Result<RemovedPluginPackage>::Error(sdk_status(
            ErrorCode::kCacheCorrupt, "plugin store registry is malformed", "registry.json",
            "Restore or rebuild the plugin store registry before uninstalling."));
    }

    OrderedJson retained = OrderedJson::array();
    std::optional<OrderedJson> removed_entry;
    for (const auto& entry : registry["packages"]) {
        const bool matches = entry.is_object() &&
                             entry.value("plugin_id", std::string{}) == plugin_id &&
                             entry.value("plugin_version", std::string{}) == plugin_version;
        if (matches) {
            if (removed_entry.has_value()) {
                return Result<RemovedPluginPackage>::Error(sdk_status(
                    ErrorCode::kCacheCorrupt, "plugin store contains duplicate package identities",
                    "registry.json.packages",
                    "Rebuild the registry from installed package directories."));
            }
            removed_entry = entry;
        } else {
            retained.push_back(entry);
        }
    }
    if (!removed_entry.has_value()) {
        return Result<RemovedPluginPackage>::Error(
            sdk_status(ErrorCode::kPluginNotFound, "plugin package is not installed",
                       "registry.json.packages", "Refresh the plugin list before uninstalling."));
    }

    const auto install_root =
        io::path_from_utf8(removed_entry->value("install_root", std::string{}));
    if (install_root.empty() || !std::filesystem::is_directory(install_root, ec) || ec ||
        !path_is_within(install_root, plugin_store_root)) {
        return Result<RemovedPluginPackage>::Error(
            sdk_status(ErrorCode::kCacheCorrupt,
                       "registered plugin install root is missing or escapes the plugin store",
                       "registry.json.packages.install_root",
                       "Repair the registry without deleting arbitrary filesystem paths."));
    }

    const auto previous_generation = registry.value("generation", std::uint64_t{0});
    if (previous_generation == std::numeric_limits<std::uint64_t>::max()) {
        return Result<RemovedPluginPackage>::Error(
            sdk_status(ErrorCode::kResourceExhausted, "plugin store generation is exhausted",
                       "registry.json.generation",
                       "Create a new plugin store and reinstall validated packages."));
    }
    const auto generation = previous_generation + 1U;
    registry["packages"] = std::move(retained);
    registry["generation"] = generation;

    const auto staging_parent = plugin_store_root / ".staging";
    const auto transaction_token =
        std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
    const auto staged_removal = staging_parent / ("u-" + transaction_token);
    std::filesystem::create_directories(staging_parent, ec);
    if (ec) {
        return Result<RemovedPluginPackage>::Error(
            sdk_status(ErrorCode::kIoError, "failed to create uninstall staging directory",
                       io::path_to_utf8(staging_parent),
                       "Close plugin files and verify plugin store permissions."));
    }
    std::filesystem::rename(install_root, staged_removal, ec);
    if (ec) {
        std::filesystem::remove(staging_parent, ec);
        return Result<RemovedPluginPackage>::Error(sdk_status(
            ErrorCode::kIoError, "failed to stage plugin removal", io::path_to_utf8(install_root),
            "Stop active runs using this plugin and retry."));
    }

    const auto restore_transaction = [&](Status failure) {
        failure = append_rollback_failure(std::move(failure),
                                          write_text_file(registry_path, registry_text.value()));
        std::error_code rollback_ec;
        std::filesystem::rename(staged_removal, install_root, rollback_ec);
        if (rollback_ec)
            failure = append_rollback_failure(
                std::move(failure),
                sdk_status(ErrorCode::kIoError, rollback_ec.message(),
                           io::path_to_utf8(staged_removal),
                           "Restore the retained removed package before retrying."));
        std::filesystem::remove(staging_parent, rollback_ec);
        return failure;
    };
    auto status = write_text_file(registry_path, registry.dump());
    if (!status.ok())
        return Result<RemovedPluginPackage>::Error(restore_transaction(std::move(status)));

    if (options.hot_reload != nullptr) {
        std::vector<PluginManifest> manifests;
        for (const auto& entry : registry["packages"]) {
            if (!entry.is_object()) continue;
            auto text = read_text_file(
                io::path_from_utf8(entry.value("install_root", std::string{})) / "manifest.json",
                "registry.json.packages.manifest");
            if (text.is_error())
                return Result<RemovedPluginPackage>::Error(restore_transaction(text.status()));
            auto manifest = PluginManifest::parse_json(text.value());
            if (!manifest.ok())
                return Result<RemovedPluginPackage>::Error(restore_transaction(manifest.status()));
            manifests.push_back(std::move(manifest).value());
        }
        auto installed_generation = options.hot_reload->install_generation(std::move(manifests));
        if (installed_generation.is_error() || installed_generation.value() != generation) {
            return Result<RemovedPluginPackage>::Error(restore_transaction(
                installed_generation.is_error()
                    ? installed_generation.status()
                    : sdk_status(ErrorCode::kPluginVersionMismatch,
                                 "plugin store and hot reload generations diverged",
                                 "registry.json.generation",
                                 "Reopen the Engine against a clean plugin store.")));
        }
    }

    std::filesystem::remove_all(staged_removal, ec);
    std::filesystem::remove(staging_parent, ec);

    RemovedPluginPackage removed;
    removed.plugin_id = std::string(plugin_id);
    removed.plugin_version = std::string(plugin_version);
    removed.former_install_root = install_root;
    removed.generation = generation;
    return Result<RemovedPluginPackage>::Ok(std::move(removed));
}

}  // namespace sdk_detail

Result<InstalledPluginPackage> install_apkg_package(const std::filesystem::path& package_root,
                                                    const PluginInstallOptions& options) {
    auto writer = sdk_detail::PluginStoreWriteGuard::acquire(options.plugin_store_root);
    if (!writer.ok()) return Result<InstalledPluginPackage>::Error(writer.status());
    auto locked_options = options;
    locked_options.plugin_store_root = writer.value().store_root();
    return sdk_detail::install_apkg_package_under_write_lock(package_root, locked_options,
                                                             writer.value());
}

Result<RemovedPluginPackage> uninstall_apkg_package(std::string_view plugin_id,
                                                    std::string_view plugin_version,
                                                    const PluginInstallOptions& options) {
    auto writer = sdk_detail::PluginStoreWriteGuard::acquire(options.plugin_store_root);
    if (!writer.ok()) return Result<RemovedPluginPackage>::Error(writer.status());
    auto locked_options = options;
    locked_options.plugin_store_root = writer.value().store_root();
    return sdk_detail::uninstall_apkg_package_under_write_lock(plugin_id, plugin_version,
                                                               locked_options, writer.value());
}

}  // namespace openocean::plugin
