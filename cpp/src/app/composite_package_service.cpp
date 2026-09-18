#include "composite_package_service.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <functional>
#include <map>
#include <nlohmann/json.hpp>
#include <set>
#include <system_error>
#include <utility>

#include "openocean/contracts/identifiers.hpp"
#include "openocean/io/json.hpp"
#include "openocean/resource/atomic_file_writer.hpp"

namespace openocean::app::detail {
namespace {

namespace fs = std::filesystem;

[[nodiscard]] Status service_status(ErrorCode code, std::string message, std::string field_path,
                                    std::string suggestion) {
    return Status::Error(code, std::move(message), "app.composite_package_service", {}, {},
                         std::move(field_path), std::move(suggestion));
}

[[nodiscard]] bool valid_id(std::string_view id) noexcept {
    if (id.empty() || id.size() > 128U) return false;
    return std::all_of(id.begin(), id.end(), [](const char raw) {
        const auto ch = static_cast<unsigned char>(raw);
        return std::isalnum(ch) != 0 || ch == '_' || ch == '-' || ch == '.';
    });
}

[[nodiscard]] std::string safe_path_token(std::string_view value) {
    std::string token;
    token.reserve(value.size());
    for (const char raw : value) {
        const auto ch = static_cast<unsigned char>(raw);
        token.push_back(std::isalnum(ch) != 0 || ch == '.' || ch == '-' || ch == '_'
                            ? static_cast<char>(ch)
                            : '_');
    }
    return token.empty() ? std::string("composite") : token;
}

[[nodiscard]] bool path_is_within(const fs::path& candidate, const fs::path& root) {
    const auto relative = candidate.lexically_relative(root);
    if (relative.empty() || relative == ".") return candidate == root;
    return !relative.is_absolute() &&
           std::none_of(relative.begin(), relative.end(),
                        [](const fs::path& component) { return component == ".."; });
}

[[nodiscard]] Result<fs::path> bounded_output_path(const fs::path& requested,
                                                   const fs::path& root) {
    if (requested.empty() || root.empty()) {
        return Result<fs::path>::Error(service_status(
            ErrorCode::kInvalidArgument, "composite output path is empty", "output_path",
            "Choose an .apkg path below the configured export root."));
    }
    std::error_code ec;
    fs::create_directories(root, ec);
    if (ec) {
        return Result<fs::path>::Error(
            service_status(ErrorCode::kIoError, "failed to create composite export root",
                           "engine.export_root", "Configure a writable export root."));
    }
    const auto canonical_root = fs::weakly_canonical(root, ec);
    if (ec) {
        return Result<fs::path>::Error(
            service_status(ErrorCode::kIoError, "failed to canonicalize composite export root",
                           "engine.export_root", "Configure a valid export root."));
    }
    auto candidate = requested.is_absolute() ? requested : canonical_root / requested;
    fs::create_directories(candidate.parent_path(), ec);
    if (ec) {
        return Result<fs::path>::Error(
            service_status(ErrorCode::kIoError, "failed to create composite output directory",
                           "output_path", "Choose a writable directory below export root."));
    }
    auto parent = fs::weakly_canonical(candidate.parent_path(), ec);
    if (ec) {
        return Result<fs::path>::Error(
            service_status(ErrorCode::kInvalidArgument, "composite output parent is invalid",
                           "output_path", "Choose a directory below export root."));
    }
    candidate = parent / candidate.filename();
    if (!path_is_within(candidate, canonical_root) || candidate.extension() != ".apkg") {
        return Result<fs::path>::Error(
            service_status(ErrorCode::kInvalidArgument,
                           "composite output must be an .apkg below the configured export root",
                           "output_path", "Use a relative .apkg output path."));
    }
    return Result<fs::path>::Ok(std::move(candidate));
}

[[nodiscard]] plugin::RuntimeResolveOptions resolve_options(const EngineConfig& config,
                                                            const std::string& plugin_id,
                                                            const std::string& plugin_version) {
    plugin::RuntimeResolveOptions options;
    options.plugin_store_root = config.plugin_store_root;
    options.plugin_id = plugin_id;
    options.plugin_version = plugin_version;
    return options;
}

class ScopedStagingDirectory final {
public:
    explicit ScopedStagingDirectory(fs::path path) : path_(std::move(path)) {}
    ~ScopedStagingDirectory() noexcept {
        std::error_code ec;
        fs::remove_all(path_, ec);
    }

    ScopedStagingDirectory(const ScopedStagingDirectory&) = delete;
    ScopedStagingDirectory& operator=(const ScopedStagingDirectory&) = delete;

    [[nodiscard]] const fs::path& path() const noexcept { return path_; }

private:
    fs::path path_;
};

[[nodiscard]] Status write_staged_asset(const fs::path& staging_root, const fs::path& relative_path,
                                        std::string_view contents) {
    if (relative_path.empty() || relative_path.is_absolute() ||
        std::any_of(relative_path.begin(), relative_path.end(), [](const fs::path& component) {
            return component.empty() || component == "." || component == "..";
        })) {
        return service_status(ErrorCode::kInvalidArgument,
                              "composite asset path is not safe for staging", "assets.asset_path",
                              "Use normalized project-relative Blueprint asset paths.");
    }
    const auto target = staging_root / relative_path;
    if (!path_is_within(target.lexically_normal(), staging_root.lexically_normal())) {
        return service_status(ErrorCode::kPermissionDenied,
                              "composite asset path escapes the staging root", "assets.asset_path",
                              "Keep every packaged Blueprint asset below the project root.");
    }
    std::error_code ec;
    fs::create_directories(target.parent_path(), ec);
    if (ec) {
        return service_status(ErrorCode::kIoError,
                              "failed to create composite asset staging directory",
                              "assets.asset_path", "Use a writable Engine workspace root.");
    }
    resource::AtomicFileWriter writer(target);
    auto status = writer.open();
    if (!status.ok()) return status;
    status = writer.write(contents.data(), contents.size());
    if (!status.ok()) return status;
    return writer.commit();
}

[[nodiscard]] const plugin::GeneratedFile* package_file(const plugin::ApkgPackage& package,
                                                        std::string_view relative_path) {
    const auto found = std::find_if(
        package.files.begin(), package.files.end(),
        [&](const auto& file) { return file.relative_path.generic_string() == relative_path; });
    return found == package.files.end() ? nullptr : &*found;
}

[[nodiscard]] Result<plugin::PluginPackageSpec> package_spec(const plugin::ApkgPackage& package) {
    const auto* file = package_file(package, "package-spec.json");
    if (file == nullptr) {
        return Result<plugin::PluginPackageSpec>::Error(service_status(
            ErrorCode::kFieldMissing, "installed dependency has no PackageSpec",
            "package-spec.json", "Rebuild the dependency with the Official Builder."));
    }
    return plugin::plugin_package_spec_from_json(file->content);
}

[[nodiscard]] Result<std::string> first_interface_hash(const plugin::ApkgPackage& package) {
    const auto* file = package_file(package, "package.json");
    if (file == nullptr) {
        return Result<std::string>::Error(
            service_status(ErrorCode::kFieldMissing, "installed dependency has no package metadata",
                           "package.json", "Rebuild the dependency with the Official Builder."));
    }
    auto decoded = io::parse_json(file->content);
    if (!decoded.ok()) return Result<std::string>::Error(decoded.status());
    const auto& metadata = decoded.value();
    if (!metadata.is_object() || !metadata.contains("interfaces") ||
        !metadata["interfaces"].is_array() || metadata["interfaces"].empty() ||
        !metadata["interfaces"].front().is_object()) {
        return Result<std::string>::Error(service_status(
            ErrorCode::kSchemaViolation, "installed dependency has no stable interface hash",
            "package.json.interfaces", "Publish at least one Stable ABI interface."));
    }
    const auto hash = metadata["interfaces"].front().value("interface_hash", "");
    if (hash.empty()) {
        return Result<std::string>::Error(service_status(
            ErrorCode::kSchemaViolation, "installed dependency interface hash is empty",
            "package.json.interfaces[0].interface_hash",
            "Rebuild the dependency from its canonical schema."));
    }
    return Result<std::string>::Ok(hash);
}

[[nodiscard]] bool is_framework_node(const blueprint::Node& node) {
    return node.plugin_id.empty() || node.plugin_id == "openocean.builtin" ||
           node.plugin_id == "openocean.flow" || node.plugin_id == "openocean.language" ||
           node.manifest_node_id == "Builtin.Language";
}

}  // namespace

Result<CompositePackageInspection> CompositePackageService::inspect(
    const std::string& plugin_id, const std::string& plugin_version) const {
    auto resolved =
        plugin::resolve_composite_package(resolve_options(config_, plugin_id, plugin_version));
    if (resolved.is_error()) {
        return Result<CompositePackageInspection>::Error(resolved.status());
    }
    const auto& definition = resolved.value().package_spec.execution.composite;
    if (!definition.has_value())
        return Result<CompositePackageInspection>::Error(
            ErrorCode::kSchemaViolation, "resolved package is missing its composite definition");
    const auto& spec = *definition;
    CompositePackageInspection inspection;
    inspection.plugin_id = resolved.value().entry.plugin_id;
    inspection.plugin_version = resolved.value().entry.plugin_version;
    inspection.package_digest = resolved.value().entry.package_digest;
    inspection.root_asset_id = spec.root_asset_id;
    inspection.root_content_digest = spec.content_digest;
    inspection.root_execution_digest = spec.execution_digest;
    inspection.max_call_depth = spec.max_call_depth;
    inspection.assets = spec.assets;
    if (inspection.assets.empty()) {
        inspection.assets.push_back(plugin::CompositeAssetSpec{
            spec.root_asset_path, spec.root_asset_id, resolved.value().root_asset.asset_type,
            spec.content_digest, spec.execution_digest});
    }
    for (const auto& asset : resolved.value().assets) {
        inspection.assets_by_id.emplace(asset.asset_id.value(), asset);
    }
    inspection.assets_by_id.try_emplace(resolved.value().root_asset.asset_id.value(),
                                        resolved.value().root_asset);
    inspection.public_bindings = spec.public_bindings;
    inspection.dependencies = spec.dependencies;
    return Result<CompositePackageInspection>::Ok(std::move(inspection));
}

Result<CompositeDependencyGraph> CompositePackageService::dependency_graph(
    const std::string& plugin_id, const std::string& plugin_version) const try {
    auto root =
        plugin::resolve_composite_package(resolve_options(config_, plugin_id, plugin_version));
    if (root.is_error()) return Result<CompositeDependencyGraph>::Error(root.status());
    const auto identity = [](std::string_view id, std::string_view version) {
        auto parsed = contracts::PackageVersionKey::parse(id, version);
        if (!parsed.ok()) throw std::invalid_argument(parsed.status().message());
        return parsed.value();
    };
    CompositeDependencyGraph graph;
    const auto root_key = identity(root.value().entry.plugin_id, root.value().entry.plugin_version);
    auto root_wire = root_key.legacy_text();
    if (!root_wire.ok()) return Result<CompositeDependencyGraph>::Error(root_wire.status());
    graph.root = root_wire.value();
    std::map<contracts::PackageVersionKey, CompositeDependencyNode> nodes;
    std::map<contracts::PackageVersionKey, std::vector<contracts::PackageVersionKey>> adjacency;
    std::vector<plugin::PluginDependencySpec> pending;
    const auto append_node = [&](const plugin::PluginStoreEntry& entry, std::string interface_hash,
                                 bool composite,
                                 const std::vector<plugin::PluginDependencySpec>& dependencies) {
        CompositeDependencyNode node;
        node.plugin_id = entry.plugin_id;
        node.plugin_version = entry.plugin_version;
        node.package_digest = entry.package_digest;
        node.interface_hash = std::move(interface_hash);
        node.composite = composite;
        for (const auto& dependency : dependencies) {
            auto child = identity(dependency.plugin_id, dependency.version);
            auto wire = child.legacy_text();
            if (!wire.ok()) throw std::invalid_argument(wire.status().message());
            node.dependencies.push_back(wire.value());
            adjacency[identity(entry.plugin_id, entry.plugin_version)].push_back(std::move(child));
        }
        nodes.emplace(identity(entry.plugin_id, entry.plugin_version), std::move(node));
    };
    const auto& root_definition = root.value().package_spec.execution.composite;
    if (!root_definition.has_value())
        return Result<CompositeDependencyGraph>::Error(
            ErrorCode::kSchemaViolation, "dependency root is missing its composite definition");
    const auto& root_dependencies = root_definition->dependencies;
    append_node(root.value().entry, {}, true, root_dependencies);
    pending.insert(pending.end(), root_dependencies.begin(), root_dependencies.end());
    for (std::size_t index = 0; index < pending.size(); ++index) {
        if (nodes.size() >= 256U) {
            return Result<CompositeDependencyGraph>::Error(
                service_status(ErrorCode::kResourceExhausted,
                               "composite dependency graph exceeds the 256-package budget",
                               "dependencies", "Reduce the recursive dependency graph."));
        }
        const auto dependency = pending[index];
        const auto key = identity(dependency.plugin_id, dependency.version);
        if (const auto existing = nodes.find(key); existing != nodes.end()) {
            if (existing->second.package_digest != dependency.package_digest ||
                (!existing->second.interface_hash.empty() &&
                 existing->second.interface_hash != dependency.interface_hash)) {
                return Result<CompositeDependencyGraph>::Error(service_status(
                    ErrorCode::kPluginVersionMismatch,
                    "the same dependency identity resolves to conflicting locked facts",
                    key.diagnostic(),
                    "Use one exact package digest and interface hash per version."));
            }
            continue;
        }
        auto entry = plugin::find_installed_plugin(config_.plugin_store_root, dependency.plugin_id,
                                                   dependency.version);
        if (entry.is_error()) return Result<CompositeDependencyGraph>::Error(entry.status());
        if (entry.value().package_digest != dependency.package_digest) {
            return Result<CompositeDependencyGraph>::Error(service_status(
                ErrorCode::kPluginVersionMismatch,
                "installed dependency digest does not match the recursive lock", key.diagnostic(),
                "Install the exact immutable dependency package."));
        }
        auto child_options = resolve_options(config_, dependency.plugin_id, dependency.version);
        auto kind = plugin::resolve_package_execution_kind(child_options);
        if (kind.is_error()) return Result<CompositeDependencyGraph>::Error(kind.status());
        std::vector<plugin::PluginDependencySpec> children;
        const bool is_composite = kind.value() == plugin::PackageExecutionKind::kBlueprintProgram;
        if (is_composite) {
            auto child = plugin::resolve_composite_package(child_options);
            if (child.is_error()) {
                return Result<CompositeDependencyGraph>::Error(child.status());
            }
            const auto& child_definition = child.value().package_spec.execution.composite;
            if (!child_definition.has_value())
                return Result<CompositeDependencyGraph>::Error(
                    ErrorCode::kSchemaViolation, "dependency is missing its composite definition");
            children = child_definition->dependencies;
            pending.insert(pending.end(), children.begin(), children.end());
        }
        append_node(entry.value(), dependency.interface_hash, is_composite, children);
    }

    std::map<contracts::PackageVersionKey, std::uint8_t> visit_state;
    std::function<Status(const contracts::PackageVersionKey&, std::uint32_t)> visit;
    visit = [&](const contracts::PackageVersionKey& key, std::uint32_t depth) -> Status {
        if (depth > 16U) {
            return service_status(ErrorCode::kResourceExhausted,
                                  "composite dependency depth exceeds 16", key.diagnostic(),
                                  "Reduce nested composite package depth.");
        }
        if (visit_state[key] == 1U) {
            return service_status(ErrorCode::kInvalidArgument,
                                  "composite dependency graph contains a cycle", key.diagnostic(),
                                  "Remove recursive package dependencies.");
        }
        if (visit_state[key] == 2U) return Status::Ok();
        visit_state[key] = 1U;
        const auto found = nodes.find(key);
        if (found == nodes.end()) {
            return service_status(ErrorCode::kMissingDependency,
                                  "dependency graph references an unresolved package",
                                  key.diagnostic(), "Install and lock the exact dependency.");
        }
        for (const auto& child : adjacency[key]) {
            auto status = visit(child, depth + 1U);
            if (!status.ok()) return status;
        }
        visit_state[key] = 2U;
        return Status::Ok();
    };
    auto cycle_status = visit(root_key, 0U);
    if (!cycle_status.ok()) {
        return Result<CompositeDependencyGraph>::Error(std::move(cycle_status));
    }
    for (auto& [key, node] : nodes) {
        (void)key;
        std::sort(node.dependencies.begin(), node.dependencies.end());
        graph.nodes.push_back(std::move(node));
    }
    return Result<CompositeDependencyGraph>::Ok(std::move(graph));
} catch (const std::exception& error) {
    return Result<CompositeDependencyGraph>::Error(ErrorCode::kInvalidArgument, error.what());
}

Result<CompositeDerivationResult> CompositePackageService::derive(
    project::ProjectWorkspace& workspace, DeriveCompositeRequest request) const {
    auto resolved = plugin::resolve_composite_package(
        resolve_options(config_, request.plugin_id, request.plugin_version));
    if (resolved.is_error()) {
        return Result<CompositeDerivationResult>::Error(resolved.status());
    }
    auto relative_root = request.relative_asset_root;
    if (relative_root.empty()) {
        relative_root = fs::path("Assets/Blueprints/Derived") /
                        (safe_path_token(resolved.value().entry.plugin_id) + "-" +
                         safe_path_token(resolved.value().entry.plugin_version));
    }
    if (relative_root.is_absolute() ||
        std::any_of(relative_root.begin(), relative_root.end(),
                    [](const fs::path& part) { return part == ".."; })) {
        return Result<CompositeDerivationResult>::Error(service_status(
            ErrorCode::kInvalidArgument, "derived asset root must be a safe project-relative path",
            "relative_asset_root", "Choose a path below Assets/Blueprints."));
    }
    project::BlueprintTransaction transaction;
    auto transaction_id = project::AssetId::generate();
    if (transaction_id.is_error()) {
        return Result<CompositeDerivationResult>::Error(transaction_id.status());
    }
    transaction.transaction_id = transaction_id.value();
    transaction.author = request.author.empty() ? "studio" : std::move(request.author);
    transaction.expected_sequence = workspace.sequence();
    const auto& definition = resolved.value().package_spec.execution.composite;
    if (!definition.has_value())
        return Result<CompositeDerivationResult>::Error(
            ErrorCode::kSchemaViolation, "derived package is missing its composite definition");
    const auto& declared_assets = definition->assets;
    CompositeDerivationResult derivation;
    derivation.source_plugin_id = resolved.value().entry.plugin_id;
    derivation.source_plugin_version = resolved.value().entry.plugin_version;
    derivation.source_package_digest = resolved.value().entry.package_digest;
    derivation.root_asset_id = resolved.value().root_asset.asset_id;
    for (auto asset : resolved.value().assets) {
        if (workspace.store().registry().find(asset.asset_id) != nullptr) {
            return Result<CompositeDerivationResult>::Error(service_status(
                ErrorCode::kInvalidArgument,
                "a derived Blueprint AssetId already exists in the project", asset.asset_id.value(),
                "Remove the existing derivation or build a new package identity."));
        }
        asset.document.graph.metadata.ui["openocean.source.plugin_id"] =
            resolved.value().entry.plugin_id;
        asset.document.graph.metadata.ui["openocean.source.plugin_version"] =
            resolved.value().entry.plugin_version;
        asset.document.graph.metadata.ui["openocean.source.package_digest"] =
            resolved.value().entry.package_digest;
        auto refreshed = asset.document.refresh_content_digest();
        if (!refreshed.ok()) {
            return Result<CompositeDerivationResult>::Error(std::move(refreshed));
        }
        const auto declared = std::find_if(
            declared_assets.begin(), declared_assets.end(),
            [&](const auto& value) { return value.asset_id == asset.asset_id.value(); });
        const auto filename = declared == declared_assets.end()
                                  ? fs::path(asset.asset_id.value() + ".oobp.json")
                                  : fs::path(declared->asset_path).filename();
        project::AssetCommand create;
        create.kind = project::AssetCommandKind::kCreate;
        create.asset_id = asset.asset_id;
        create.relative_path = relative_root / filename;
        create.asset = std::move(asset);
        derivation.asset_ids.push_back(create.asset_id);
        transaction.commands.push_back(std::move(create));
    }
    auto applied = workspace.apply(std::move(transaction));
    if (applied.is_error()) {
        return Result<CompositeDerivationResult>::Error(applied.status());
    }
    derivation.transaction = applied.value();
    return Result<CompositeDerivationResult>::Ok(std::move(derivation));
}

Result<CompositeBuildResult> CompositePackageService::build(project::ProjectWorkspace& workspace,
                                                            BuildCompositeRequest request) const {
    if (!valid_id(request.plugin_id) || !valid_id(request.plugin_version) ||
        request.display_name.empty()) {
        return Result<CompositeBuildResult>::Error(
            service_status(ErrorCode::kInvalidArgument,
                           "new composite plugin identity, version, and display name are required",
                           "plugin", "Use stable dot-separated ids and a non-empty display name."));
    }
    auto output = bounded_output_path(request.output_path, config_.export_root);
    if (output.is_error()) return Result<CompositeBuildResult>::Error(output.status());
    std::error_code ec;
    if (fs::exists(output.value(), ec)) {
        return Result<CompositeBuildResult>::Error(service_status(
            ErrorCode::kInvalidArgument, "composite output package already exists", "output_path",
            "Choose a new version or remove the old export explicitly."));
    }
    const auto working_assets = workspace.list_working_assets(true);
    std::map<std::string, project::WorkingAssetSummary> summaries;
    for (const auto& summary : working_assets) {
        summaries.emplace(summary.asset_id.value(), summary);
    }

    plugin::PluginPackageSpec canonical_spec;
    std::vector<project::BlueprintAsset> packaged_assets;
    project::AssetId root_asset_id;
    if (!request.source_plugin_id.empty()) {
        auto source = plugin::resolve_composite_package(
            resolve_options(config_, request.source_plugin_id, request.source_plugin_version));
        if (source.is_error()) return Result<CompositeBuildResult>::Error(source.status());
        canonical_spec = source.value().package_spec;
        packaged_assets = source.value().assets;
        root_asset_id = source.value().root_asset.asset_id;
    } else {
        if (request.project_root_asset_id.empty()) {
            return Result<CompositeBuildResult>::Error(service_status(
                ErrorCode::kFieldMissing,
                "project-root publishing requires a root Blueprint AssetId",
                "project_root_asset_id", "Select the workflow or function asset to publish."));
        }
        root_asset_id = request.project_root_asset_id;
        std::vector<project::AssetId> pending{root_asset_id};
        std::set<std::string> visited;
        for (std::size_t index = 0; index < pending.size(); ++index) {
            const auto asset_id = pending[index];
            if (!visited.insert(asset_id.value()).second) continue;
            const auto summary = summaries.find(asset_id.value());
            if (summary == summaries.end() || summary->second.deleted) {
                return Result<CompositeBuildResult>::Error(service_status(
                    ErrorCode::kMissingDependency,
                    "project Blueprint asset closure contains a missing or deleted asset",
                    asset_id.value(),
                    "Restore every referenced Blueprint asset before publishing."));
            }
            auto asset = workspace.load_working_asset(asset_id);
            if (asset.is_error()) return Result<CompositeBuildResult>::Error(asset.status());
            for (const auto& dependency : asset.value().dependencies) {
                pending.push_back(dependency.asset_id);
            }
            packaged_assets.push_back(std::move(asset).value());
        }

        std::map<contracts::PackageVersionKey, plugin::PluginDependencySpec> dependency_locks;
        std::map<std::string, plugin::EditorPayloadSpec> payloads_by_schema;
        for (const auto& asset : packaged_assets) {
            for (const auto& node : asset.document.graph.nodes) {
                if (is_framework_node(node)) continue;
                if (node.plugin_version.empty()) {
                    return Result<CompositeBuildResult>::Error(service_status(
                        ErrorCode::kPluginVersionMismatch,
                        "project Blueprint plugin node is not pinned to a version", node.id,
                        "Select one exact installed plugin version before publishing."));
                }
                auto parsed_identity =
                    contracts::PackageVersionKey::parse(node.plugin_id, node.plugin_version);
                if (!parsed_identity.ok())
                    return Result<CompositeBuildResult>::Error(parsed_identity.status());
                const auto identity = parsed_identity.value();
                if (dependency_locks.contains(identity)) continue;
                auto entry = plugin::find_installed_plugin(config_.plugin_store_root,
                                                           node.plugin_id, node.plugin_version);
                if (entry.is_error()) return Result<CompositeBuildResult>::Error(entry.status());
                auto dependency_package = plugin::inspect_apkg_package(entry.value().install_root);
                if (dependency_package.is_error()) {
                    return Result<CompositeBuildResult>::Error(dependency_package.status());
                }
                auto dependency_spec = package_spec(dependency_package.value());
                if (dependency_spec.is_error()) {
                    return Result<CompositeBuildResult>::Error(dependency_spec.status());
                }
                auto interface_hash = first_interface_hash(dependency_package.value());
                if (interface_hash.is_error()) {
                    return Result<CompositeBuildResult>::Error(interface_hash.status());
                }
                dependency_locks.emplace(identity,
                                         plugin::PluginDependencySpec{
                                             .plugin_id = entry.value().plugin_id,
                                             .version = entry.value().plugin_version,
                                             .package_digest = entry.value().package_digest,
                                             .interface_hash = interface_hash.value(),
                                         });
                for (const auto& payload : dependency_spec.value().plugin.spec.payloads) {
                    payloads_by_schema.try_emplace(payload.schema_id, payload);
                }
            }
        }

        plugin::EditorPluginSpec editor_spec;
        editor_spec.plugin_id = request.plugin_id;
        editor_spec.version = request.plugin_version;
        editor_spec.name = request.display_name;
        editor_spec.abi_version = "m20-sdk";
        plugin::EditorNodeSpec public_node;
        public_node.id = "Composite.Run";
        public_node.display_name = request.display_name;
        const auto append_unique = [](std::vector<std::string>& values, const std::string& value) {
            if (std::find(values.begin(), values.end(), value) == values.end()) {
                values.push_back(value);
            }
        };
        std::set<std::string> public_schema_ids;
        for (const auto& binding : request.public_bindings) {
            if (binding.kind != plugin::CompositePortKind::kData) continue;
            if (binding.schema_id.empty()) {
                return Result<CompositeBuildResult>::Error(service_status(
                    ErrorCode::kFieldMissing, "public data binding requires a schema id",
                    binding.public_pin_id, "Bind the public port to a typed internal data pin."));
            }
            const auto payload = payloads_by_schema.find(binding.schema_id);
            if (payload == payloads_by_schema.end()) {
                return Result<CompositeBuildResult>::Error(service_status(
                    ErrorCode::kMissingDependency,
                    "public binding schema is not exported by a locked dependency",
                    binding.schema_id, "Install the owning plugin and bind an exact schema."));
            }
            if (public_schema_ids.insert(binding.schema_id).second) {
                editor_spec.payloads.push_back(payload->second);
            }
            auto& schema_ids = binding.direction == plugin::CompositePortDirection::kInput
                                   ? public_node.input_schema_ids
                                   : public_node.output_schema_ids;
            append_unique(schema_ids, binding.schema_id);
        }
        if (editor_spec.payloads.empty()) {
            editor_spec.payloads.push_back(plugin::opaque_json_payload(
                request.plugin_id + ".internal.v1", "1", "payload",
                "Internal composite package identity schema; not exposed as a public port."));
        }
        editor_spec.nodes.push_back(std::move(public_node));
        auto sdk_package = plugin::build_sdk_package_from_spec(
            editor_spec, plugin::SdkExecutorKind::kBlueprintProgram, {}, false, {});
        sdk_package.license_text = "UNLICENSED";
        canonical_spec.format = std::string(plugin::kPluginPackageSpecV2Format);
        canonical_spec.plugin = std::move(sdk_package);
        canonical_spec.nodes.push_back(plugin::PackageNodeContract{
            "Composite.Run", plugin::PluginNodeRole::kAlgorithm, std::nullopt,
            plugin::PluginNodeActivationMode::kExecAction});
        canonical_spec.execution.kind = plugin::PackageExecutionKind::kBlueprintProgram;
        plugin::CompositeProgramSpec composite;
        composite.root_asset_id = root_asset_id.value();
        composite.max_call_depth = 64;
        composite.public_bindings = request.public_bindings;
        for (const auto& [identity, dependency] : dependency_locks) {
            (void)identity;
            composite.dependencies.push_back(dependency);
        }
        canonical_spec.execution.composite = std::move(composite);
    }

    auto& composite = *canonical_spec.execution.composite;
    composite.assets.clear();
    std::vector<std::pair<fs::path, std::string>> staged_assets;
    for (const auto& source_asset : packaged_assets) {
        auto asset = workspace.load_working_asset(source_asset.asset_id);
        if (asset.is_error()) {
            return Result<CompositeBuildResult>::Error(
                service_status(ErrorCode::kMissingDependency,
                               "derived project is missing a packaged Blueprint asset",
                               source_asset.asset_id.value(),
                               "Derive the composite package before rebuilding it."));
        }
        const auto summary = summaries.find(source_asset.asset_id.value());
        if (summary == summaries.end() || summary->second.deleted) {
            return Result<CompositeBuildResult>::Error(service_status(
                ErrorCode::kMissingDependency,
                "derived Blueprint asset is not active in the project registry",
                source_asset.asset_id.value(), "Restore the asset before building."));
        }
        auto execution_digest = asset.value().document.compute_execution_digest();
        if (execution_digest.is_error()) {
            return Result<CompositeBuildResult>::Error(execution_digest.status());
        }
        composite.assets.push_back(plugin::CompositeAssetSpec{
            summary->second.relative_path, asset.value().asset_id.value(), asset.value().asset_type,
            asset.value().document.content_digest, execution_digest.value()});
        staged_assets.emplace_back(summary->second.relative_path, asset.value().to_json());
        if (asset.value().asset_id == root_asset_id) {
            composite.root_asset_path = summary->second.relative_path;
            composite.root_asset_id = asset.value().asset_id.value();
            composite.content_digest = asset.value().document.content_digest;
            composite.execution_digest = execution_digest.value();
        }
    }
    if (!request.public_bindings.empty() && !request.source_plugin_id.empty()) {
        composite.public_bindings = std::move(request.public_bindings);
    }
    auto editor_spec = canonical_spec.plugin.spec;
    editor_spec.plugin_id = std::move(request.plugin_id);
    editor_spec.version = std::move(request.plugin_version);
    editor_spec.name = std::move(request.display_name);
    auto rebuilt_plugin =
        plugin::build_sdk_package_from_spec(editor_spec, plugin::SdkExecutorKind::kBlueprintProgram,
                                            {}, false, canonical_spec.plugin.sdk_log);
    rebuilt_plugin.license_text = canonical_spec.plugin.license_text;
    rebuilt_plugin.certification_fault_fixture = canonical_spec.plugin.certification_fault_fixture;
    canonical_spec.plugin = std::move(rebuilt_plugin);

    // Keep this internal path short: packaged project-relative asset paths may
    // already be deep, and the atomic writer adds its own temporary suffix.
    const auto staging_root =
        config_.workspace_root / ".cb" /
        std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
    std::error_code staging_ec;
    if (!fs::create_directories(staging_root, staging_ec) || staging_ec) {
        return Result<CompositeBuildResult>::Error(service_status(
            ErrorCode::kIoError, "failed to create isolated composite build staging root",
            "engine.workspace_root", "Configure a writable Engine workspace root."));
    }
    ScopedStagingDirectory staging(staging_root);
    for (const auto& [relative_path, contents] : staged_assets) {
        auto status = write_staged_asset(staging.path(), relative_path, contents);
        if (!status.ok()) {
            return Result<CompositeBuildResult>::Error(std::move(status));
        }
    }

    plugin::CompositeApkgBuildOptions build_options;
    build_options.authoring_root = staging.path();
    build_options.dependency_store_root = config_.plugin_store_root;
    build_options.bundle_dependencies = request.bundle_dependencies;
    auto built =
        plugin::build_composite_apkg_archive(canonical_spec, output.value(), build_options);
    if (built.is_error()) return Result<CompositeBuildResult>::Error(built.status());
    auto validation = validate(built.value().package_root, plugin::ApkgValidationProfile::kStatic);
    if (!validation.ok()) {
        fs::remove(built.value().package_root, ec);
        return Result<CompositeBuildResult>::Error(validation.status);
    }
    CompositeBuildResult result;
    result.package_path = built.value().package_root;
    result.package_digest = built.value().package_digest;
    result.validation = std::move(validation);
    return Result<CompositeBuildResult>::Ok(std::move(result));
}

plugin::ApkgValidationReport CompositePackageService::validate(
    const fs::path& package_path, plugin::ApkgValidationProfile profile) const {
    plugin::ApkgValidationOptions options;
    options.package_root = package_path;
    options.profile = profile;
    options.isolation_root =
        config_.workspace_root / "validation" /
        ("composite-" +
         std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    options.forbidden_plugin_store_root = config_.plugin_store_root;
    return plugin::ApkgValidator{}.validate(options);
}

}  // namespace openocean::app::detail
