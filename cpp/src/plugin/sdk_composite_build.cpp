#include <algorithm>
#include <chrono>
#include <filesystem>
#include <functional>
#include <map>
#include <nlohmann/json.hpp>
#include <system_error>
#include <utility>

#include "openocean/contracts/identifiers.hpp"
#include "openocean/io/json.hpp"
#include "openocean/io/path_encoding.hpp"
#include "openocean/plugin/sdk.hpp"
#include "openocean/project/models.hpp"
#include "sdk_codegen.hpp"
#include "sdk_diagnostics.hpp"
#include "sdk_files.hpp"
#include "sdk_package_spec.hpp"

namespace openocean::plugin {
using PackageKey = contracts::PackageVersionKey;
using OrderedJson = nlohmann::ordered_json;
namespace sdk_detail {}
using namespace sdk_detail;

Result<ApkgPackage> build_composite_apkg_archive(const PluginPackageSpec& spec,
                                                 const std::filesystem::path& archive_path,
                                                 const CompositeApkgBuildOptions& options) {
    const auto validation = validate_plugin_package_spec(spec);
    if (!validation.ok()) {
        return Result<ApkgPackage>::Error(
            validation_status(validation, "cannot build composite APKG from invalid package spec"));
    }
    if (spec.execution.kind != PackageExecutionKind::kBlueprintProgram ||
        !spec.execution.composite.has_value()) {
        return Result<ApkgPackage>::Error(
            sdk_status(ErrorCode::kInvalidArgument,
                       "composite APKG build requires blueprint_program execution",
                       "execution.kind", "Declare a PackageSpec v2 composite program."));
    }
    if (options.authoring_root.empty()) {
        return Result<ApkgPackage>::Error(sdk_status(
            ErrorCode::kInvalidArgument, "composite authoring root is required", "authoring_root",
            "Pass the project or export root containing the root asset."));
    }

    std::error_code ec;
    const auto authoring_root = std::filesystem::weakly_canonical(options.authoring_root, ec);
    if (ec || !std::filesystem::is_directory(authoring_root, ec) || ec) {
        return Result<ApkgPackage>::Error(
            sdk_status(ErrorCode::kInvalidArgument, "composite authoring root is invalid",
                       "authoring_root", "Pass an existing local authoring directory."));
    }
    const auto& composite = *spec.execution.composite;
    ApkgBuildOptions build_options;
    build_options.include_samples = false;
    auto asset_specs = composite.assets;
    if (asset_specs.empty()) {
        asset_specs.push_back(CompositeAssetSpec{composite.root_asset_path,
                                                 composite.root_asset_id,
                                                 {},
                                                 composite.content_digest,
                                                 composite.execution_digest});
    }
    std::optional<project::BlueprintAsset> root_asset;
    for (std::size_t index = 0; index < asset_specs.size(); ++index) {
        const auto& declared = asset_specs[index];
        const auto field_path = "execution.composite.assets[" + std::to_string(index) + "]";
        const auto asset_path =
            std::filesystem::weakly_canonical(authoring_root / declared.asset_path, ec);
        if (ec || !std::filesystem::is_regular_file(asset_path, ec) || ec ||
            !path_is_within(asset_path, authoring_root)) {
            return Result<ApkgPackage>::Error(
                sdk_status(ErrorCode::kInvalidArgument,
                           "composite Blueprint asset is missing or escapes the authoring root",
                           field_path + ".asset_path",
                           "Package every declared .oobp.json below the authoring root."));
        }
        auto asset_text =
            read_text_file(asset_path, field_path + ".asset_path", 64U * 1024U * 1024U);
        if (asset_text.is_error()) {
            return Result<ApkgPackage>::Error(asset_text.status());
        }
        auto asset = project::BlueprintAsset::from_json(asset_text.value());
        if (asset.is_error()) return Result<ApkgPackage>::Error(asset.status());
        auto execution_digest = asset.value().document.compute_execution_digest();
        if (execution_digest.is_error()) {
            return Result<ApkgPackage>::Error(execution_digest.status());
        }
        const auto expected_type =
            declared.asset_type.empty() ? asset.value().asset_type : declared.asset_type;
        if (asset.value().asset_id.value() != declared.asset_id ||
            asset.value().asset_type != expected_type ||
            asset.value().document.content_digest != declared.content_digest ||
            execution_digest.value() != declared.execution_digest) {
            return Result<ApkgPackage>::Error(
                sdk_status(ErrorCode::kCacheCorrupt,
                           "composite Blueprint asset facts do not match PackageSpec", field_path,
                           "Refresh the composite PackageSpec from the current Blueprint assets."));
        }
        if (declared.asset_id == composite.root_asset_id) {
            root_asset = std::move(asset).value();
        }
        build_options.additional_files.push_back(GeneratedFile{
            GeneratedFileKind::kBlueprintAsset,
            declared.asset_path,
            asset_text.value(),
        });
    }

    if (!root_asset) {
        return Result<ApkgPackage>::Error(sdk_status(
            ErrorCode::kMissingDependency, "composite root asset is not packaged",
            "execution.composite.root_asset_id", "Package the declared root Blueprint asset."));
    }
    for (std::size_t index = 0; index < composite.public_bindings.size(); ++index) {
        const auto& binding = composite.public_bindings[index];
        const auto path = "execution.composite.public_bindings[" + std::to_string(index) + "]";
        if (binding.internal_asset_id != composite.root_asset_id) {
            return Result<ApkgPackage>::Error(sdk_status(
                ErrorCode::kMissingDependency, "public binding must target the root asset",
                path + ".internal_asset_id", "Expose nested interfaces through the root asset."));
        }
        const auto* pin =
            root_asset->document.graph.find_pin(binding.internal_node_id, binding.internal_pin_id);
        const auto expected_direction = binding.direction == CompositePortDirection::kInput
                                            ? blueprint::PinDirection::kOutput
                                            : blueprint::PinDirection::kInput;
        const auto expected_kind =
            binding.kind == CompositePortKind::kExec
                ? blueprint::PinKind::kExec
                : (binding.kind == CompositePortKind::kEvent ? blueprint::PinKind::kEvent
                                                             : blueprint::PinKind::kData);
        if (pin == nullptr || pin->direction != expected_direction || pin->kind != expected_kind ||
            (expected_kind == blueprint::PinKind::kData &&
             (pin->schema_id != binding.schema_id || pin->type_id != binding.type_id))) {
            return Result<ApkgPackage>::Error(Status::Error(
                ErrorCode::kTypeMismatch, "public binding does not match the internal pin contract",
                "plugin.sdk", binding.internal_node_id, binding.internal_pin_id, path,
                "Map public inputs to internal outputs and public outputs to internal inputs; "
                "match kind, schema and type."));
        }
    }

    OrderedJson dependency_lock{
        {"format", "openocean.plugin_dependency_lock.v1"},
        {"dependencies", OrderedJson::array()},
    };
    for (const auto& dependency : composite.dependencies) {
        dependency_lock["dependencies"].push_back(dependency_json(dependency));
    }
    build_options.additional_files.push_back(GeneratedFile{
        GeneratedFileKind::kDependencyLock,
        "dependencies.lock.json",
        dependency_lock.dump(),
    });

    std::uint64_t bundled_bytes = 0;
    if (options.bundle_dependencies && !composite.dependencies.empty()) {
        if (options.dependency_store_root.empty()) {
            return Result<ApkgPackage>::Error(sdk_status(
                ErrorCode::kInvalidArgument,
                "dependency store root is required when bundling dependencies",
                "dependency_store_root",
                "Pass the validated plugin store used to resolve exact dependency locks."));
        }
        const auto store_root =
            std::filesystem::weakly_canonical(options.dependency_store_root, ec);
        if (ec || !std::filesystem::is_directory(store_root, ec) || ec) {
            return Result<ApkgPackage>::Error(
                sdk_status(ErrorCode::kInvalidArgument, "dependency store root is invalid",
                           "dependency_store_root", "Pass an existing plugin store."));
        }
        auto registry_text = read_text_file(store_root / "registry.json", "registry.json");
        if (registry_text.is_error()) {
            return Result<ApkgPackage>::Error(registry_text.status());
        }
        auto parsed_registry = io::parse_json(registry_text.value());
        if (!parsed_registry.ok()) return Result<ApkgPackage>::Error(parsed_registry.status());
        const OrderedJson registry = std::move(parsed_registry).value();
        if (!registry.is_object() || !registry.contains("packages") ||
            !registry["packages"].is_array()) {
            return Result<ApkgPackage>::Error(
                sdk_status(ErrorCode::kCacheCorrupt, "dependency store registry is malformed",
                           "registry.json", "Rebuild the plugin registry before bundling."));
        }

        const auto dependency_identity = [](std::string_view plugin_id, std::string_view version) {
            return PackageKey{contracts::PackageId(std::string(plugin_id)),
                              contracts::PluginVersion(std::string(version))};
        };
        const auto root_dependency_key =
            dependency_identity(spec.plugin.spec.plugin_id, spec.plugin.spec.version);
        std::vector<std::pair<PluginDependencySpec, std::size_t>> pending;
        pending.reserve(composite.dependencies.size());
        std::transform(composite.dependencies.begin(), composite.dependencies.end(),
                       std::back_inserter(pending), [](const PluginDependencySpec& dependency) {
                           return std::pair<PluginDependencySpec, std::size_t>{dependency, 1U};
                       });
        std::map<PackageKey, PluginDependencySpec> resolved;
        std::map<PackageKey, std::vector<PackageKey>> dependency_graph;
        for (const auto& dependency : composite.dependencies) {
            dependency_graph[root_dependency_key].push_back(
                dependency_identity(dependency.plugin_id, dependency.version));
        }

        std::size_t bundled_count = 0;
        std::size_t pending_index = 0;
        while (pending_index < pending.size()) {
            const auto [dependency, depth] = pending[pending_index++];
            const auto dependency_key =
                dependency_identity(dependency.plugin_id, dependency.version);
            if (dependency_key == root_dependency_key) {
                return Result<ApkgPackage>::Error(sdk_status(
                    ErrorCode::kInvalidArgument,
                    "composite dependency graph contains a cycle to the root package",
                    dependency_key.diagnostic(), "Remove recursive package dependencies."));
            }
            if (depth > options.max_dependency_depth) {
                return Result<ApkgPackage>::Error(sdk_status(
                    ErrorCode::kResourceExhausted,
                    "composite dependency depth exceeds build budget", dependency_key.diagnostic(),
                    "Flatten or split the dependency graph."));
            }
            const auto resolved_it = resolved.find(dependency_key);
            if (resolved_it != resolved.end()) {
                if (resolved_it->second.package_digest != dependency.package_digest ||
                    resolved_it->second.interface_hash != dependency.interface_hash) {
                    return Result<ApkgPackage>::Error(sdk_status(
                        ErrorCode::kPluginVersionMismatch,
                        "dependency graph binds one plugin version to conflicting facts",
                        dependency_key.diagnostic(),
                        "Use one immutable package digest and interface hash per version."));
                }
                continue;
            }
            const OrderedJson* match = nullptr;
            for (const auto& entry : registry["packages"]) {
                if (!entry.is_object() || entry.value("plugin_id", "") != dependency.plugin_id ||
                    entry.value("plugin_version", "") != dependency.version) {
                    continue;
                }
                if (match != nullptr) {
                    return Result<ApkgPackage>::Error(sdk_status(
                        ErrorCode::kCacheCorrupt,
                        "dependency store contains duplicate package identities",
                        "registry.json.packages", "Rebuild the plugin registry before bundling."));
                }
                match = &entry;
            }
            if (match == nullptr) {
                return Result<ApkgPackage>::Error(
                    sdk_status(ErrorCode::kPluginNotFound, "locked dependency is not installed",
                               dependency.plugin_id,
                               "Install the exact dependency before using --bundle-dependencies."));
            }
            if (match->value("package_digest", "") != dependency.package_digest) {
                return Result<ApkgPackage>::Error(
                    sdk_status(ErrorCode::kPluginVersionMismatch,
                               "installed dependency digest does not match dependency lock",
                               dependency.plugin_id,
                               "Install the exact locked dependency version and digest."));
            }
            bool interface_match = false;
            if (match->contains("interfaces") && (*match)["interfaces"].is_array()) {
                for (const auto& interface_entry : (*match)["interfaces"]) {
                    interface_match =
                        interface_match ||
                        (interface_entry.is_object() &&
                         interface_entry.value("interface_hash", "") == dependency.interface_hash);
                }
            }
            if (!interface_match) {
                return Result<ApkgPackage>::Error(sdk_status(
                    ErrorCode::kPluginVersionMismatch,
                    "installed dependency interface hash does not match dependency lock",
                    dependency.plugin_id,
                    "Rebuild the composite against the installed dependency interface."));
            }
            const auto install_root =
                io::path_from_utf8(match->value("install_root", std::string{}));
            if (!std::filesystem::is_directory(install_root, ec) || ec ||
                !path_is_within(install_root, store_root)) {
                return Result<ApkgPackage>::Error(
                    sdk_status(ErrorCode::kCacheCorrupt,
                               "dependency install root is missing or escapes the plugin store",
                               dependency.plugin_id, "Repair the plugin store before bundling."));
            }
            if (++bundled_count > options.max_package_count) {
                return Result<ApkgPackage>::Error(sdk_status(
                    ErrorCode::kResourceExhausted, "composite package count exceeds budget",
                    "dependencies", "Reduce the dependency graph size."));
            }
            const auto nonce = std::chrono::steady_clock::now().time_since_epoch().count();
            const auto temporary_archive =
                std::filesystem::temp_directory_path() /
                ("openocean-composite-dependency-" + std::to_string(nonce) + "-" +
                 std::to_string(bundled_count) + ".apkg");
            std::filesystem::remove(temporary_archive, ec);
            auto packed = pack_apkg_archive(install_root, temporary_archive);
            if (packed.is_error()) {
                std::filesystem::remove(temporary_archive, ec);
                return Result<ApkgPackage>::Error(packed.status());
            }
            if (packed.value().package_digest != dependency.package_digest) {
                std::filesystem::remove(temporary_archive, ec);
                return Result<ApkgPackage>::Error(sdk_status(
                    ErrorCode::kCacheCorrupt,
                    "bundled dependency changed after registry validation", dependency.plugin_id,
                    "Reinstall the dependency from a validated APKG."));
            }
            const auto package_spec_it =
                std::find_if(packed.value().files.begin(), packed.value().files.end(),
                             [](const GeneratedFile& file) {
                                 return rel_string(file.relative_path) == "package-spec.json";
                             });
            if (package_spec_it != packed.value().files.end()) {
                auto dependency_spec = plugin_package_spec_from_json(package_spec_it->content);
                if (dependency_spec.is_error()) {
                    std::filesystem::remove(temporary_archive, ec);
                    return Result<ApkgPackage>::Error(dependency_spec.status());
                }
                if (dependency_spec.value().execution.kind ==
                        PackageExecutionKind::kBlueprintProgram &&
                    dependency_spec.value().execution.composite.has_value()) {
                    for (const auto& transitive :
                         dependency_spec.value().execution.composite->dependencies) {
                        dependency_graph[dependency_key].push_back(
                            dependency_identity(transitive.plugin_id, transitive.version));
                        pending.emplace_back(transitive, depth + 1U);
                    }
                }
            }
            auto archive_content = read_binary_file_content(temporary_archive);
            std::filesystem::remove(temporary_archive, ec);
            if (archive_content.empty()) {
                return Result<ApkgPackage>::Error(
                    sdk_status(ErrorCode::kIoError, "bundled dependency archive is empty",
                               dependency.plugin_id, "Retry the composite build."));
            }
            const auto archive_size = static_cast<std::uint64_t>(archive_content.size());
            if (archive_size > options.max_total_uncompressed_bytes - bundled_bytes) {
                return Result<ApkgPackage>::Error(
                    sdk_status(ErrorCode::kResourceExhausted,
                               "bundled dependency bytes exceed aggregate budget", "dependencies",
                               "Reduce bundled dependencies or use reference mode."));
            }
            bundled_bytes += archive_size;
            resolved.emplace(dependency_key, dependency);
            build_options.additional_files.push_back(GeneratedFile{
                GeneratedFileKind::kBundledPackage,
                std::filesystem::path("dependencies") / (safe_token(dependency.plugin_id) + "-" +
                                                         safe_token(dependency.version) + ".apkg"),
                std::move(archive_content),
            });
        }

        std::map<PackageKey, int> visit_state;
        std::function<Status(const PackageKey&)> visit_dependency;
        visit_dependency = [&](const PackageKey& key) -> Status {
            const auto state = visit_state[key];
            if (state == 1) {
                return sdk_status(ErrorCode::kInvalidArgument,
                                  "composite dependency graph contains a cycle", key.diagnostic(),
                                  "Remove recursive package dependencies.");
            }
            if (state == 2) return Status::Ok();
            visit_state[key] = 1;
            const auto graph_it = dependency_graph.find(key);
            if (graph_it != dependency_graph.end()) {
                for (const auto& child : graph_it->second) {
                    auto status = visit_dependency(child);
                    if (!status.ok()) return status;
                }
            }
            visit_state[key] = 2;
            return Status::Ok();
        };
        auto graph_status = visit_dependency(root_dependency_key);
        if (!graph_status.ok()) {
            return Result<ApkgPackage>::Error(std::move(graph_status));
        }
    }

    auto package = build_sdk_package_from_spec(spec.plugin.spec, SdkExecutorKind::kBlueprintProgram,
                                               {}, false, spec.plugin.sdk_log);
    package.license_text = spec.plugin.license_text;
    package.certification_fault_fixture = spec.plugin.certification_fault_fixture;
    package.package_spec = plugin_package_spec_to_json(spec);

    const auto nonce = std::chrono::steady_clock::now().time_since_epoch().count();
    const auto staging = std::filesystem::temp_directory_path() /
                         ("openocean-composite-build-" + std::to_string(nonce) + ".apkg");
    std::filesystem::remove_all(staging, ec);
    auto built = build_apkg_package(package, staging, build_options);
    if (built.is_error()) {
        std::filesystem::remove_all(staging, ec);
        return built;
    }
    auto packed = pack_apkg_archive(staging, archive_path);
    std::filesystem::remove_all(staging, ec);
    return packed;
}

}  // namespace openocean::plugin
