#include "composite_package_service.hpp"

#include "openocean/resource/atomic_file_writer.hpp"

#include <algorithm>
#include <chrono>
#include <cctype>
#include <functional>
#include <map>
#include <set>
#include <system_error>
#include <utility>

namespace openocean::app::detail {
namespace {

namespace fs = std::filesystem;

[[nodiscard]] Status service_status(ErrorCode code, std::string message,
                                    std::string field_path,
                                    std::string suggestion) {
    return Status::Error(code, std::move(message), "app.composite_package_service",
                         {}, {}, std::move(field_path), std::move(suggestion));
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

[[nodiscard]] bool path_is_within(const fs::path& candidate,
                                  const fs::path& root) {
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
            ErrorCode::kInvalidArgument, "composite output path is empty",
            "output_path", "Choose an .apkg path below the configured export root."));
    }
    std::error_code ec;
    fs::create_directories(root, ec);
    if (ec) {
        return Result<fs::path>::Error(service_status(
            ErrorCode::kIoError, "failed to create composite export root",
            "engine.export_root", "Configure a writable export root."));
    }
    const auto canonical_root = fs::weakly_canonical(root, ec);
    if (ec) {
        return Result<fs::path>::Error(service_status(
            ErrorCode::kIoError, "failed to canonicalize composite export root",
            "engine.export_root", "Configure a valid export root."));
    }
    auto candidate = requested.is_absolute() ? requested : canonical_root / requested;
    fs::create_directories(candidate.parent_path(), ec);
    if (ec) {
        return Result<fs::path>::Error(service_status(
            ErrorCode::kIoError, "failed to create composite output directory",
            "output_path", "Choose a writable directory below export root."));
    }
    auto parent = fs::weakly_canonical(candidate.parent_path(), ec);
    if (ec) {
        return Result<fs::path>::Error(service_status(
            ErrorCode::kInvalidArgument, "composite output parent is invalid",
            "output_path", "Choose a directory below export root."));
    }
    candidate = parent / candidate.filename();
    if (!path_is_within(candidate, canonical_root) ||
        candidate.extension() != ".apkg") {
        return Result<fs::path>::Error(service_status(
            ErrorCode::kInvalidArgument,
            "composite output must be an .apkg below the configured export root",
            "output_path", "Use a relative .apkg output path."));
    }
    return Result<fs::path>::Ok(std::move(candidate));
}

[[nodiscard]] plugin::RuntimeResolveOptions resolve_options(
    const EngineConfig& config, const std::string& plugin_id,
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

[[nodiscard]] Status write_staged_asset(const fs::path& staging_root,
                                        const fs::path& relative_path,
                                        std::string_view contents) {
    if (relative_path.empty() || relative_path.is_absolute() ||
        std::any_of(relative_path.begin(), relative_path.end(),
                    [](const fs::path& component) {
                        return component.empty() || component == "." || component == "..";
                    })) {
        return service_status(ErrorCode::kInvalidArgument,
                              "composite asset path is not safe for staging",
                              "assets.asset_path",
                              "Use normalized project-relative Blueprint asset paths.");
    }
    const auto target = staging_root / relative_path;
    if (!path_is_within(target.lexically_normal(), staging_root.lexically_normal())) {
        return service_status(ErrorCode::kPermissionDenied,
                              "composite asset path escapes the staging root",
                              "assets.asset_path",
                              "Keep every packaged Blueprint asset below the project root.");
    }
    std::error_code ec;
    fs::create_directories(target.parent_path(), ec);
    if (ec) {
        return service_status(ErrorCode::kIoError,
                              "failed to create composite asset staging directory",
                              "assets.asset_path",
                              "Use a writable Engine workspace root.");
    }
    resource::AtomicFileWriter writer(target);
    auto status = writer.open();
    if (!status.ok()) return status;
    status = writer.write(contents.data(), contents.size());
    if (!status.ok()) return status;
    return writer.commit();
}

}  // namespace

Result<CompositePackageInspection> CompositePackageService::inspect(
    const std::string& plugin_id, const std::string& plugin_version) const {
    auto resolved = plugin::resolve_composite_package(
        resolve_options(config_, plugin_id, plugin_version));
    if (resolved.is_error()) {
        return Result<CompositePackageInspection>::Error(resolved.status());
    }
    const auto& spec = *resolved.value().package_spec.execution.composite;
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
            spec.root_asset_path, spec.root_asset_id,
            resolved.value().root_asset.asset_type, spec.content_digest,
            spec.execution_digest});
    }
    inspection.public_bindings = spec.public_bindings;
    inspection.dependencies = spec.dependencies;
    return Result<CompositePackageInspection>::Ok(std::move(inspection));
}

Result<CompositeDependencyGraph> CompositePackageService::dependency_graph(
    const std::string& plugin_id, const std::string& plugin_version) const {
    auto root = plugin::resolve_composite_package(
        resolve_options(config_, plugin_id, plugin_version));
    if (root.is_error()) return Result<CompositeDependencyGraph>::Error(root.status());
    const auto identity = [](std::string_view id, std::string_view version) {
        return std::string(id) + "@" + std::string(version);
    };
    CompositeDependencyGraph graph;
    graph.root = identity(root.value().entry.plugin_id,
                          root.value().entry.plugin_version);
    std::map<std::string, CompositeDependencyNode> nodes;
    std::vector<plugin::PluginDependencySpec> pending;
    const auto append_node = [&](const plugin::PluginStoreEntry& entry,
                                 std::string interface_hash, bool composite,
                                 const std::vector<plugin::PluginDependencySpec>& dependencies) {
        CompositeDependencyNode node;
        node.plugin_id = entry.plugin_id;
        node.plugin_version = entry.plugin_version;
        node.package_digest = entry.package_digest;
        node.interface_hash = std::move(interface_hash);
        node.composite = composite;
        for (const auto& dependency : dependencies) {
            node.dependencies.push_back(identity(dependency.plugin_id,
                                                 dependency.version));
        }
        nodes.emplace(identity(entry.plugin_id, entry.plugin_version), std::move(node));
    };
    const auto& root_dependencies =
        root.value().package_spec.execution.composite->dependencies;
    append_node(root.value().entry, {}, true, root_dependencies);
    pending.insert(pending.end(), root_dependencies.begin(), root_dependencies.end());
    for (std::size_t index = 0; index < pending.size(); ++index) {
        if (nodes.size() >= 256U) {
            return Result<CompositeDependencyGraph>::Error(service_status(
                ErrorCode::kResourceExhausted,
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
                    key, "Use one exact package digest and interface hash per version."));
            }
            continue;
        }
        auto entry = plugin::find_installed_plugin(
            config_.plugin_store_root, dependency.plugin_id, dependency.version);
        if (entry.is_error()) return Result<CompositeDependencyGraph>::Error(entry.status());
        if (entry.value().package_digest != dependency.package_digest) {
            return Result<CompositeDependencyGraph>::Error(service_status(
                ErrorCode::kPluginVersionMismatch,
                "installed dependency digest does not match the recursive lock",
                key, "Install the exact immutable dependency package."));
        }
        auto child_options = resolve_options(
            config_, dependency.plugin_id, dependency.version);
        auto kind = plugin::resolve_package_execution_kind(child_options);
        if (kind.is_error()) return Result<CompositeDependencyGraph>::Error(kind.status());
        std::vector<plugin::PluginDependencySpec> children;
        const bool is_composite =
            kind.value() == plugin::PackageExecutionKind::kBlueprintProgram;
        if (is_composite) {
            auto child = plugin::resolve_composite_package(child_options);
            if (child.is_error()) {
                return Result<CompositeDependencyGraph>::Error(child.status());
            }
            children = child.value().package_spec.execution.composite->dependencies;
            pending.insert(pending.end(), children.begin(), children.end());
        }
        append_node(entry.value(), dependency.interface_hash, is_composite, children);
    }

    std::map<std::string, std::uint8_t> visit_state;
    std::function<Status(const std::string&, std::uint32_t)> visit;
    visit = [&](const std::string& key, std::uint32_t depth) -> Status {
        if (depth > 16U) {
            return service_status(ErrorCode::kResourceExhausted,
                                  "composite dependency depth exceeds 16", key,
                                  "Reduce nested composite package depth.");
        }
        if (visit_state[key] == 1U) {
            return service_status(ErrorCode::kInvalidArgument,
                                  "composite dependency graph contains a cycle", key,
                                  "Remove recursive package dependencies.");
        }
        if (visit_state[key] == 2U) return Status::Ok();
        visit_state[key] = 1U;
        const auto found = nodes.find(key);
        if (found == nodes.end()) {
            return service_status(ErrorCode::kMissingDependency,
                                  "dependency graph references an unresolved package", key,
                                  "Install and lock the exact dependency.");
        }
        for (const auto& child : found->second.dependencies) {
            auto status = visit(child, depth + 1U);
            if (!status.ok()) return status;
        }
        visit_state[key] = 2U;
        return Status::Ok();
    };
    auto cycle_status = visit(graph.root, 0U);
    if (!cycle_status.ok()) {
        return Result<CompositeDependencyGraph>::Error(std::move(cycle_status));
    }
    for (auto& [key, node] : nodes) {
        (void)key;
        std::sort(node.dependencies.begin(), node.dependencies.end());
        graph.nodes.push_back(std::move(node));
    }
    return Result<CompositeDependencyGraph>::Ok(std::move(graph));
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
            ErrorCode::kInvalidArgument,
            "derived asset root must be a safe project-relative path",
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
    const auto& declared_assets =
        resolved.value().package_spec.execution.composite->assets;
    CompositeDerivationResult derivation;
    derivation.source_plugin_id = resolved.value().entry.plugin_id;
    derivation.source_plugin_version = resolved.value().entry.plugin_version;
    derivation.source_package_digest = resolved.value().entry.package_digest;
    derivation.root_asset_id = resolved.value().root_asset.asset_id;
    for (auto asset : resolved.value().assets) {
        if (workspace.store().registry().find(asset.asset_id) != nullptr) {
            return Result<CompositeDerivationResult>::Error(service_status(
                ErrorCode::kInvalidArgument,
                "a derived Blueprint AssetId already exists in the project",
                asset.asset_id.value(),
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
            declared_assets.begin(), declared_assets.end(), [&](const auto& value) {
                return value.asset_id == asset.asset_id.value();
            });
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

Result<CompositeBuildResult> CompositePackageService::build(
    project::ProjectWorkspace& workspace, BuildCompositeRequest request) const {
    if (!valid_id(request.plugin_id) || !valid_id(request.plugin_version) ||
        request.display_name.empty()) {
        return Result<CompositeBuildResult>::Error(service_status(
            ErrorCode::kInvalidArgument,
            "new composite plugin identity, version, and display name are required",
            "plugin", "Use stable dot-separated ids and a non-empty display name."));
    }
    auto output = bounded_output_path(request.output_path, config_.export_root);
    if (output.is_error()) return Result<CompositeBuildResult>::Error(output.status());
    std::error_code ec;
    if (fs::exists(output.value(), ec)) {
        return Result<CompositeBuildResult>::Error(service_status(
            ErrorCode::kInvalidArgument, "composite output package already exists",
            "output_path", "Choose a new version or remove the old export explicitly."));
    }
    auto source = plugin::resolve_composite_package(resolve_options(
        config_, request.source_plugin_id, request.source_plugin_version));
    if (source.is_error()) return Result<CompositeBuildResult>::Error(source.status());

    auto package_spec = source.value().package_spec;
    const auto working_assets = workspace.list_working_assets(true);
    auto& composite = *package_spec.execution.composite;
    composite.assets.clear();
    std::vector<std::pair<fs::path, std::string>> staged_assets;
    for (const auto& source_asset : source.value().assets) {
        auto asset = workspace.load_working_asset(source_asset.asset_id);
        if (asset.is_error()) {
            return Result<CompositeBuildResult>::Error(service_status(
                ErrorCode::kMissingDependency,
                "derived project is missing a packaged Blueprint asset",
                source_asset.asset_id.value(),
                "Derive the composite package before rebuilding it."));
        }
        const auto summary = std::find_if(
            working_assets.begin(), working_assets.end(), [&](const auto& value) {
                return value.asset_id == source_asset.asset_id;
            });
        if (summary == working_assets.end() || summary->deleted) {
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
            summary->relative_path, asset.value().asset_id.value(), asset.value().asset_type,
            asset.value().document.content_digest, execution_digest.value()});
        staged_assets.emplace_back(summary->relative_path, asset.value().to_json());
        if (asset.value().asset_id == source.value().root_asset.asset_id) {
            composite.root_asset_path = summary->relative_path;
            composite.root_asset_id = asset.value().asset_id.value();
            composite.content_digest = asset.value().document.content_digest;
            composite.execution_digest = execution_digest.value();
        }
    }
    if (!request.public_bindings.empty()) {
        composite.public_bindings = std::move(request.public_bindings);
    }
    auto editor_spec = package_spec.plugin.spec;
    editor_spec.plugin_id = std::move(request.plugin_id);
    editor_spec.version = std::move(request.plugin_version);
    editor_spec.name = std::move(request.display_name);
    auto rebuilt_plugin = plugin::build_sdk_package_from_spec(
        editor_spec, plugin::SdkExecutorKind::kBlueprintProgram, {}, false,
        package_spec.plugin.sdk_log);
    rebuilt_plugin.license_text = package_spec.plugin.license_text;
    rebuilt_plugin.certification_fault_fixture =
        package_spec.plugin.certification_fault_fixture;
    package_spec.plugin = std::move(rebuilt_plugin);

    // Keep this internal path short: packaged project-relative asset paths may
    // already be deep, and the atomic writer adds its own temporary suffix.
    const auto staging_root = config_.workspace_root / ".cb" /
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
    auto built = plugin::build_composite_apkg_archive(
        package_spec, output.value(), build_options);
    if (built.is_error()) return Result<CompositeBuildResult>::Error(built.status());
    auto validation = validate(built.value().package_root,
                               plugin::ApkgValidationProfile::kStatic);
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
    options.isolation_root = config_.workspace_root / "validation" /
        ("composite-" + std::to_string(
            std::chrono::steady_clock::now().time_since_epoch().count()));
    options.forbidden_plugin_store_root = config_.plugin_store_root;
    return plugin::ApkgValidator{}.validate(options);
}

}  // namespace openocean::app::detail
