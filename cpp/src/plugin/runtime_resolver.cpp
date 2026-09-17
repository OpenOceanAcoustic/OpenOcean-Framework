#include "openocean/plugin/runtime_resolver.hpp"

#include <algorithm>
#include <chrono>
#include <fstream>
#include <limits>
#include <nlohmann/json.hpp>
#include <set>
#include <sstream>
#include <system_error>
#include <tuple>
#include <utility>

#include "openocean/contracts/identifiers.hpp"
#include "openocean/identity/execution_identity.hpp"
#include "openocean/identity/semantic_value.hpp"
#include "openocean/io/json.hpp"
#include "openocean/io/path_encoding.hpp"
#include "openocean/io/read_text_file.hpp"

namespace openocean::plugin {
namespace {

using Json = nlohmann::ordered_json;
namespace fs = std::filesystem;

constexpr std::uintmax_t kMaxResolverJsonBytes = 32ULL * 1024ULL * 1024ULL;

[[nodiscard]] std::vector<compiler::CompiledPackageDependency> compiled_dependency_facts(
    const std::vector<PluginDependencySpec>& dependencies) {
    std::vector<compiler::CompiledPackageDependency> facts;
    facts.reserve(dependencies.size());
    for (const auto& dependency : dependencies) {
        facts.push_back({dependency.plugin_id, dependency.version, dependency.package_digest,
                         dependency.interface_hash});
    }
    std::sort(facts.begin(), facts.end(), [](const auto& lhs, const auto& rhs) {
        return std::tie(lhs.plugin_id, lhs.plugin_version, lhs.package_digest, lhs.interface_hash) <
               std::tie(rhs.plugin_id, rhs.plugin_version, rhs.package_digest, rhs.interface_hash);
    });
    return facts;
}

[[nodiscard]] Status resolver_status(ErrorCode code, std::string message, std::string field_path,
                                     std::string suggestion) {
    return Status::Error(code, std::move(message), "plugin_runtime_resolver", {}, {},
                         std::move(field_path), std::move(suggestion));
}

[[nodiscard]] Result<std::string> read_file_limited(const fs::path& path, std::uintmax_t max_bytes,
                                                    std::string field_path) {
    std::error_code ec;
    if (!fs::exists(path, ec) || ec) {
        return Result<std::string>::Error(resolver_status(
            ErrorCode::kFileNotFound, "file does not exist: " + io::path_to_utf8(path),
            std::move(field_path), "Pass an existing file path."));
    }
    if (!fs::is_regular_file(path, ec) || ec) {
        return Result<std::string>::Error(resolver_status(
            ErrorCode::kInvalidArgument, "path is not a regular file: " + io::path_to_utf8(path),
            std::move(field_path), "Pass a regular file path."));
    }
    const auto size = fs::file_size(path, ec);
    if (ec || size > max_bytes) {
        return Result<std::string>::Error(resolver_status(
            ErrorCode::kResourceExhausted, "file is too large to read: " + io::path_to_utf8(path),
            std::move(field_path), "Keep resolver JSON artifacts under the supported size limit."));
    }

    auto read = io::read_text_file_bounded(path, static_cast<std::size_t>(max_bytes));
    if (!read.ok())
        return Result<std::string>::Error(
            resolver_status(read.status().code(), read.status().message(), std::move(field_path),
                            "Use a bounded readable JSON file."));
    return read;
}

[[nodiscard]] bool path_inside_root(const fs::path& candidate, const fs::path& root) {
    std::error_code ec;
    const auto abs_candidate = fs::weakly_canonical(candidate, ec).lexically_normal();
    if (ec) return false;
    const auto abs_root = fs::weakly_canonical(root, ec).lexically_normal();
    if (ec) return false;

    auto candidate_it = abs_candidate.begin();
    auto root_it = abs_root.begin();
    for (; root_it != abs_root.end(); ++root_it, ++candidate_it) {
        if (candidate_it == abs_candidate.end() || *candidate_it != *root_it) {
            return false;
        }
    }
    return true;
}

[[nodiscard]] Result<Json> find_process_stub_json(const ApkgPackage& package,
                                                  std::string_view manifest_node_id) {
    for (const auto& file : package.files) {
        const auto rel = io::path_to_utf8(file.relative_path);
        if (!rel.starts_with("stubs/process/") || file.relative_path.extension() != ".json") {
            continue;
        }
        auto decoded_parsed = io::parse_json(file.content, {.max_bytes = kMaxResolverJsonBytes});
        if (!decoded_parsed.ok()) return Result<Json>::Error(decoded_parsed.status());
        Json parsed = std::move(decoded_parsed).value();
        if (!parsed.is_object()) continue;
        const auto node = parsed.value("node", Json::object());
        if (parsed.value("target", std::string{}) == "process_worker" &&
            (manifest_node_id.empty() || node.value("id", std::string{}) == manifest_node_id)) {
            return Result<Json>::Ok(parsed);
        }
    }
    return Result<Json>::Error(resolver_status(
        ErrorCode::kFieldMissing, "installed package has no process worker stub", "stubs/process",
        "Build the plugin package with process_worker executor metadata."));
}

[[nodiscard]] Result<Json> find_command_stub_json(const ApkgPackage& package,
                                                  std::string_view manifest_node_id) {
    for (const auto& file : package.files) {
        const auto rel = io::path_to_utf8(file.relative_path);
        if (!rel.starts_with("stubs/command/") || file.relative_path.extension() != ".json") {
            continue;
        }
        auto decoded_parsed = io::parse_json(file.content, {.max_bytes = kMaxResolverJsonBytes});
        if (!decoded_parsed.ok()) return Result<Json>::Error(decoded_parsed.status());
        Json parsed = std::move(decoded_parsed).value();
        if (!parsed.is_object()) continue;
        const auto node = parsed.value("node", Json::object());
        if (parsed.value("target", std::string{}) == "command_executable" &&
            (manifest_node_id.empty() || node.value("id", std::string{}) == manifest_node_id)) {
            return Result<Json>::Ok(parsed);
        }
    }
    return Result<Json>::Error(resolver_status(
        ErrorCode::kFieldMissing, "installed package has no command executable stub",
        "stubs/command", "Build the package with generic_cli execution metadata."));
}

[[nodiscard]] Result<PluginPackageSpec> package_spec_from_package(const ApkgPackage& package) {
    for (const auto& file : package.files) {
        if (io::path_to_utf8(file.relative_path) == "package-spec.json") {
            return plugin_package_spec_from_json(file.content);
        }
    }
    return Result<PluginPackageSpec>::Error(
        resolver_status(ErrorCode::kFieldMissing, "installed package has no canonical package spec",
                        "package-spec.json", "Rebuild the package with the official builder."));
}

[[nodiscard]] const GeneratedFile* package_file(const ApkgPackage& package,
                                                std::string_view relative_path) {
    const auto found =
        std::find_if(package.files.begin(), package.files.end(), [&](const GeneratedFile& file) {
            return io::path_to_utf8(file.relative_path) == relative_path;
        });
    return found == package.files.end() ? nullptr : &(*found);
}

[[nodiscard]] Result<bool> package_has_interface_hash(const ApkgPackage& package,
                                                      std::string_view expected_hash) {
    const auto* metadata_file = package_file(package, "package.json");
    if (metadata_file == nullptr) return Result<bool>::Ok(false);
    auto decoded = io::parse_json(metadata_file->content, {.max_bytes = kMaxResolverJsonBytes});
    if (!decoded.ok()) return Result<bool>::Error(decoded.status());
    const auto& metadata = decoded.value();
    if (!metadata.is_object() || !metadata.contains("interfaces") ||
        !metadata["interfaces"].is_array()) {
        return Result<bool>::Ok(false);
    }
    return Result<bool>::Ok(std::any_of(
        metadata["interfaces"].begin(), metadata["interfaces"].end(), [&](const Json& entry) {
            return entry.is_object() && entry.value("interface_hash", "") == expected_hash;
        }));
}

[[nodiscard]] std::string digest_for_runtime_executable(const ApkgPackage& package,
                                                        const fs::path& executable) {
    const auto filename = executable.filename();
    for (const auto& [rel, digest] : package.file_digests) {
        const fs::path rel_path = io::path_from_utf8(rel);
        if (rel_path.filename() == filename && io::path_to_utf8(rel_path).starts_with("runtime/")) {
            return digest;
        }
    }
    return package.package_digest;
}

[[nodiscard]] Result<fs::path> resolve_installed_executable(const fs::path& install_root,
                                                            const Json& stub) {
    const fs::path declared = io::path_from_utf8(stub.value("executable", std::string{}));
    if (declared.empty()) {
        return Result<fs::path>::Error(
            resolver_status(ErrorCode::kFieldMissing, "process worker stub is missing executable",
                            "stubs/process[].executable",
                            "Regenerate the package with an executable process worker stub."));
    }

    fs::path candidate = install_root / "runtime" / declared.filename();
    std::error_code ec;
    if (!fs::is_regular_file(candidate, ec) || ec) {
        candidate = declared.is_relative() ? install_root / declared : declared;
    }
    if (!fs::is_regular_file(candidate, ec) || ec) {
        return Result<fs::path>::Error(resolver_status(
            ErrorCode::kFileNotFound, "installed process worker executable does not exist",
            "runtime.executable",
            "Rebuild and reinstall the package so runtime/<worker> is present."));
    }
    if (!path_inside_root(candidate, install_root)) {
        return Result<fs::path>::Error(resolver_status(
            ErrorCode::kInvalidArgument,
            "process worker executable is outside the installed package root", "runtime.executable",
            "Use a package-owned runtime executable, not an arbitrary external path."));
    }
    return Result<fs::path>::Ok(std::move(candidate));
}

struct PackageRuntimeFacts {
    std::map<std::string, std::string> snapshot_attributes;
};

[[nodiscard]] Result<PackageRuntimeFacts> package_runtime_facts(const ApkgPackage& package,
                                                                const PluginStoreEntry& entry) {
    PackageRuntimeFacts facts;
    facts.snapshot_attributes["package.digest"] =
        entry.package_digest.empty() ? package.package_digest : entry.package_digest;

    const auto file_it =
        std::find_if(package.files.begin(), package.files.end(),
                     [](const auto& file) { return file.relative_path == "package.json"; });
    if (file_it == package.files.end()) return Result<PackageRuntimeFacts>::Ok(std::move(facts));

    auto decoded = io::parse_json(file_it->content, {.max_bytes = kMaxResolverJsonBytes});
    if (!decoded.ok()) return Result<PackageRuntimeFacts>::Error(decoded.status());
    const auto& metadata = decoded.value();
    if (!metadata.is_object())
        return Result<PackageRuntimeFacts>::Error(ErrorCode::kParseError,
                                                  "package metadata must be an object");

    facts.snapshot_attributes["package.stable_abi_version"] =
        metadata.value("stable_abi_version", std::string{});
    facts.snapshot_attributes["package.payload_encoding"] =
        metadata.value("payload_encoding", std::string{});

    if (metadata.contains("sdk_log") && metadata["sdk_log"].is_object()) {
        const auto& sdk_log = metadata["sdk_log"];
        facts.snapshot_attributes["sdk.log.enabled"] =
            sdk_log.value("enabled", false) ? "true" : "false";
        facts.snapshot_attributes["sdk.log.minimum_level"] =
            sdk_log.value("minimum_level", std::string{});
        facts.snapshot_attributes["sdk.log.relative_log_path"] =
            sdk_log.value("relative_log_path", std::string{});
        facts.snapshot_attributes["sdk.log.max_bytes_per_run"] =
            std::to_string(sdk_log.value("max_bytes_per_run", std::uint64_t{0}));
        facts.snapshot_attributes["sdk.log.capture_stdout"] =
            sdk_log.value("capture_stdout", false) ? "true" : "false";
        facts.snapshot_attributes["sdk.log.capture_stderr"] =
            sdk_log.value("capture_stderr", false) ? "true" : "false";
    }

    if (metadata.contains("interfaces") && metadata["interfaces"].is_array() &&
        !metadata["interfaces"].empty() && metadata["interfaces"][0].is_object()) {
        const auto& iface = metadata["interfaces"][0];
        facts.snapshot_attributes["stable_abi.version"] =
            metadata.value("stable_abi_version", std::string{});
        facts.snapshot_attributes["stable_abi.encoding"] =
            metadata.value("payload_encoding", std::string{});
        facts.snapshot_attributes["stable_abi.schema_id"] = iface.value("schema_id", std::string{});
        facts.snapshot_attributes["stable_abi.schema_version"] =
            iface.value("schema_version", std::string{});
        facts.snapshot_attributes["stable_abi.interface_hash"] =
            iface.value("interface_hash", std::string{});
    }
    return Result<PackageRuntimeFacts>::Ok(std::move(facts));
}

[[nodiscard]] Result<process::ProtocolWorkerRuntimeSpec> build_protocol_runtime_spec(
    const ApkgPackage& package, const PluginStoreEntry& entry, const Json& stub,
    const fs::path& process_root, artifact::SharedArtifactStore* artifact_store,
    const std::unordered_map<std::string, std::string>& environment) {
    auto executable = resolve_installed_executable(entry.install_root, stub);
    if (executable.is_error()) {
        return Result<process::ProtocolWorkerRuntimeSpec>::Error(executable.status());
    }

    const auto node_json = stub.value("node", Json::object());
    const auto manifest_node_id =
        node_json.is_object() ? node_json.value("id", std::string{}) : std::string{};
    if (manifest_node_id.empty()) {
        return Result<process::ProtocolWorkerRuntimeSpec>::Error(resolver_status(
            ErrorCode::kFieldMissing, "process worker stub node id is missing",
            "stubs/process[].node.id", "Regenerate the package with SDK node metadata."));
    }

    const auto protocol = stub.value("protocol", std::string{});
    const auto cache_identity = stub.value("cache_identity_hint", std::string{});
    if (protocol.empty() || cache_identity.empty()) {
        return Result<process::ProtocolWorkerRuntimeSpec>::Error(resolver_status(
            ErrorCode::kFieldMissing, "process worker stub is missing protocol or cache identity",
            "stubs/process[]", "Regenerate the package with SDK process worker metadata."));
    }
    if (protocol != process::kProcessWorkerProtocolV3) {
        return Result<process::ProtocolWorkerRuntimeSpec>::Error(
            resolver_status(ErrorCode::kPluginVersionMismatch,
                            "installed plugin uses an unsupported legacy process worker protocol",
                            "stubs/process[].protocol",
                            "Rebuild the plugin with the current SDK; product packages must use "
                            "openocean.process_worker.v3."));
    }

    const auto executable_digest = digest_for_runtime_executable(package, executable.value());
    hashing::HashBuilder environment_hash;
    const std::map<std::string, std::string> ordered_environment(environment.begin(),
                                                                 environment.end());
    for (const auto& [key, value] : ordered_environment) {
        environment_hash.update_canonical_u64(key.size());
        environment_hash.update(key);
        environment_hash.update_canonical_u64(value.size());
        environment_hash.update(value);
    }
    const auto environment_fingerprint =
        environment.empty() ? std::string("env:none") : environment_hash.finalize().to_hex();

    process::ProcessPoolKey key;
    key.plugin_id = entry.plugin_id;
    key.plugin_version = entry.plugin_version;
    key.abi_version = entry.abi_version;
    key.manifest_node_id = manifest_node_id;
    key.cache_identity = cache_identity;
    key.executable_digest = executable_digest;
    key.protocol_version = protocol;
    key.environment_fingerprint = environment_fingerprint;
    key.generation = entry.generation;

    process::ProcessWorkerSpec worker;
    worker.executable = executable.value();
    worker.pool_root = process_root;
    worker.protocol_version = protocol;
    worker.cache_identity = cache_identity;
    worker.executable_digest = executable_digest;
    worker.environment_fingerprint = environment_fingerprint;
    worker.environment = environment;
    worker.init_timeout = std::chrono::milliseconds{30000};
    worker.run_timeout = std::chrono::milliseconds{120000};
    worker.control_timeout = std::chrono::milliseconds{5000};
    worker.max_stdout_bytes = std::size_t{1024U} * 1024U;
    worker.max_stderr_bytes = std::size_t{256U} * 1024U;
    worker.max_message_bytes = std::size_t{4U} * 1024U * 1024U;

    const auto capabilities = stub.value("capabilities", Json::object());
    if (capabilities.is_object() && capabilities.value("shared_artifacts", false)) {
        if (artifact_store == nullptr) {
            return Result<process::ProtocolWorkerRuntimeSpec>::Error(resolver_status(
                ErrorCode::kInvalidArgument,
                "process worker requires shared artifacts but no store was provided",
                "shared_artifacts", "Provide a SharedArtifactStore for this runtime."));
        }
        worker.shared_artifacts = artifact_store;
    }

    process::ProtocolWorkerRuntimeSpec spec;
    spec.pool_key = std::move(key);
    spec.worker = std::move(worker);
    spec.input_pin_id = "input";
    spec.output_pin_id = "output";
    spec.use_pool = true;
    auto facts = package_runtime_facts(package, entry);
    if (!facts.ok()) return Result<process::ProtocolWorkerRuntimeSpec>::Error(facts.status());
    spec.snapshot_attributes = std::move(facts).value().snapshot_attributes;
    spec.snapshot_attributes["package.install_root"] = io::path_to_utf8(entry.install_root);

    auto status = process::validate_protocol_worker_runtime_spec(spec);
    if (!status.ok()) {
        return Result<process::ProtocolWorkerRuntimeSpec>::Error(std::move(status));
    }
    return Result<process::ProtocolWorkerRuntimeSpec>::Ok(std::move(spec));
}

[[nodiscard]] blueprint::Pin make_graph_pin(std::string id, blueprint::PinDirection direction,
                                            std::string schema_id) {
    blueprint::Pin pin;
    pin.id = std::move(id);
    pin.display_name = pin.id;
    pin.direction = direction;
    pin.kind = blueprint::PinKind::kData;
    pin.schema_id = std::move(schema_id);
    pin.contract_version = 1;
    pin.type_id = pin.schema_id + ".payload";
    return pin;
}

}  // namespace

Result<PluginStoreEntry> find_installed_plugin(const fs::path& plugin_store_root,
                                               const std::string& plugin_id,
                                               const std::string& plugin_version) {
    auto entries = list_installed_plugins(plugin_store_root);
    if (entries.is_error()) return Result<PluginStoreEntry>::Error(entries.status());

    for (auto& entry : entries.value()) {
        if (entry.plugin_id != plugin_id) continue;
        if (!plugin_version.empty() && entry.plugin_version != plugin_version) continue;
        return Result<PluginStoreEntry>::Ok(std::move(entry));
    }

    return Result<PluginStoreEntry>::Error(resolver_status(
        ErrorCode::kPluginNotFound,
        plugin_version.empty() ? "plugin is not installed: " + plugin_id
                               : "plugin is not installed: " + plugin_id + "@" + plugin_version,
        "registry.json.packages", "Build and install the plugin .apkg before resolving it."));
}

Result<ResolvedPluginRuntime> resolve_process_worker_runtime(const RuntimeResolveOptions& options,
                                                             const std::string& manifest_node_id) {
    auto entry =
        find_installed_plugin(options.plugin_store_root, options.plugin_id, options.plugin_version);
    if (entry.is_error()) return Result<ResolvedPluginRuntime>::Error(entry.status());

    auto package = inspect_for_preparation(entry.value(), options.inspection);
    if (package.is_error()) return Result<ResolvedPluginRuntime>::Error(package.status());

    if (package.value().manifest.plugin_id != entry.value().plugin_id ||
        package.value().manifest.version != entry.value().plugin_version ||
        package.value().manifest.abi_version != entry.value().abi_version) {
        return Result<ResolvedPluginRuntime>::Error(resolver_status(
            ErrorCode::kPluginVersionMismatch,
            "registry facts do not match installed package manifest", "registry.json.packages",
            "Reinstall the package into a clean plugin store."));
    }

    auto stub = find_process_stub_json(package.value(), manifest_node_id);
    if (stub.is_error()) return Result<ResolvedPluginRuntime>::Error(stub.status());

    auto spec = build_protocol_runtime_spec(package.value(), entry.value(), stub.value(),
                                            options.process_root, options.shared_artifacts,
                                            options.environment);
    if (spec.is_error()) return Result<ResolvedPluginRuntime>::Error(spec.status());

    ResolvedPluginRuntime resolved;
    resolved.entry = std::move(entry).value();
    resolved.package = std::move(package).value();
    resolved.spec = std::move(spec).value();
    return Result<ResolvedPluginRuntime>::Ok(std::move(resolved));
}

Result<PackageExecutionKind> resolve_package_execution_kind(const RuntimeResolveOptions& options) {
    auto entry =
        find_installed_plugin(options.plugin_store_root, options.plugin_id, options.plugin_version);
    if (entry.is_error()) return Result<PackageExecutionKind>::Error(entry.status());
    auto package = inspect_for_preparation(entry.value(), options.inspection);
    if (package.is_error()) return Result<PackageExecutionKind>::Error(package.status());
    auto spec = package_spec_from_package(package.value());
    if (spec.is_error()) return Result<PackageExecutionKind>::Error(spec.status());
    return Result<PackageExecutionKind>::Ok(spec.value().execution.kind);
}

Result<ResolvedCompositePackage> resolve_composite_package(const RuntimeResolveOptions& options) {
    auto entry =
        find_installed_plugin(options.plugin_store_root, options.plugin_id, options.plugin_version);
    if (entry.is_error()) {
        return Result<ResolvedCompositePackage>::Error(entry.status());
    }
    auto package = inspect_for_preparation(entry.value(), options.inspection);
    if (package.is_error()) {
        return Result<ResolvedCompositePackage>::Error(package.status());
    }
    if (package.value().manifest.plugin_id != entry.value().plugin_id ||
        package.value().manifest.version != entry.value().plugin_version ||
        package.value().manifest.abi_version != entry.value().abi_version ||
        package.value().package_digest != entry.value().package_digest) {
        return Result<ResolvedCompositePackage>::Error(resolver_status(
            ErrorCode::kPluginVersionMismatch,
            "registry facts do not match installed composite package", "registry.json.packages",
            "Reinstall the immutable composite package into a clean store."));
    }

    auto package_spec = package_spec_from_package(package.value());
    if (package_spec.is_error()) {
        return Result<ResolvedCompositePackage>::Error(package_spec.status());
    }
    if (package_spec.value().execution.kind != PackageExecutionKind::kBlueprintProgram ||
        !package_spec.value().execution.composite.has_value()) {
        return Result<ResolvedCompositePackage>::Error(resolver_status(
            ErrorCode::kInvalidArgument, "installed package is not a composite blueprint program",
            "execution.kind",
            "Resolve process and CLI packages through their dedicated runtime paths."));
    }
    const auto& composite = *package_spec.value().execution.composite;
    auto asset_specs = composite.assets;
    if (asset_specs.empty()) {
        asset_specs.push_back(CompositeAssetSpec{composite.root_asset_path,
                                                 composite.root_asset_id,
                                                 {},
                                                 composite.content_digest,
                                                 composite.execution_digest});
    }
    std::vector<project::BlueprintAsset> assets;
    assets.reserve(asset_specs.size());
    std::optional<project::BlueprintAsset> root_asset;
    for (std::size_t index = 0; index < asset_specs.size(); ++index) {
        const auto& declared = asset_specs[index];
        const auto* asset_file = package_file(package.value(), declared.asset_path);
        if (asset_file == nullptr || asset_file->kind != GeneratedFileKind::kBlueprintAsset) {
            return Result<ResolvedCompositePackage>::Error(resolver_status(
                ErrorCode::kFieldMissing,
                "declared composite Blueprint asset is missing from the installed package",
                "execution.composite.assets[" + std::to_string(index) + "]",
                "Rebuild the package with every declared Blueprint asset."));
        }
        auto parsed = project::BlueprintAsset::from_json(asset_file->content);
        if (parsed.is_error()) {
            return Result<ResolvedCompositePackage>::Error(parsed.status());
        }
        auto execution_digest = parsed.value().document.compute_execution_digest();
        if (execution_digest.is_error()) {
            return Result<ResolvedCompositePackage>::Error(execution_digest.status());
        }
        const auto expected_type =
            declared.asset_type.empty() ? parsed.value().asset_type : declared.asset_type;
        if (parsed.value().asset_id.value() != declared.asset_id ||
            parsed.value().asset_type != expected_type ||
            parsed.value().document.content_digest != declared.content_digest ||
            execution_digest.value() != declared.execution_digest) {
            return Result<ResolvedCompositePackage>::Error(resolver_status(
                ErrorCode::kCacheCorrupt,
                "composite Blueprint asset facts do not match PackageSpec",
                "execution.composite.assets[" + std::to_string(index) + "]",
                "Reject the package and rebuild it from the current asset revision."));
        }
        if (parsed.value().asset_id.value() == composite.root_asset_id) {
            root_asset = parsed.value();
        }
        assets.push_back(std::move(parsed).value());
    }
    if (!root_asset.has_value()) {
        return Result<ResolvedCompositePackage>::Error(
            resolver_status(ErrorCode::kFieldMissing,
                            "composite root Blueprint asset is absent from the asset closure",
                            "execution.composite.root_asset_id",
                            "Declare the exact root asset in execution.composite.assets."));
    }

    const auto* lock_file = package_file(package.value(), "dependencies.lock.json");
    if (lock_file == nullptr || lock_file->kind != GeneratedFileKind::kDependencyLock) {
        return Result<ResolvedCompositePackage>::Error(resolver_status(
            ErrorCode::kFieldMissing, "composite package is missing its dependency lock",
            "dependencies.lock.json", "Rebuild the package with the official composite builder."));
    }
    auto decoded_lock = io::parse_json(lock_file->content, {.max_bytes = kMaxResolverJsonBytes});
    if (!decoded_lock.ok()) return Result<ResolvedCompositePackage>::Error(decoded_lock.status());
    Json lock = std::move(decoded_lock).value();
    if (!lock.is_object() || lock.value("format", "") != "openocean.plugin_dependency_lock.v1" ||
        !lock.contains("dependencies") || !lock["dependencies"].is_array() ||
        lock["dependencies"].size() != composite.dependencies.size()) {
        return Result<ResolvedCompositePackage>::Error(resolver_status(
            ErrorCode::kCacheCorrupt, "composite dependency lock is malformed",
            "dependencies.lock.json", "Reject the package and rebuild its dependency lock."));
    }

    std::vector<PluginStoreEntry> dependencies;
    dependencies.reserve(composite.dependencies.size());
    for (std::size_t index = 0; index < composite.dependencies.size(); ++index) {
        const auto& dependency = composite.dependencies[index];
        const auto& locked = lock["dependencies"][index];
        if (!locked.is_object() || locked.value("plugin_id", "") != dependency.plugin_id ||
            locked.value("version", "") != dependency.version ||
            locked.value("package_digest", "") != dependency.package_digest ||
            locked.value("interface_hash", "") != dependency.interface_hash) {
            return Result<ResolvedCompositePackage>::Error(resolver_status(
                ErrorCode::kCacheCorrupt, "dependency lock and PackageSpec have drifted",
                "dependencies.lock.json.dependencies[" + std::to_string(index) + "]",
                "Rebuild the package from one canonical dependency lock."));
        }
        auto dependency_entry = find_installed_plugin(options.plugin_store_root,
                                                      dependency.plugin_id, dependency.version);
        if (dependency_entry.is_error()) {
            return Result<ResolvedCompositePackage>::Error(dependency_entry.status());
        }
        auto dependency_package =
            inspect_for_preparation(dependency_entry.value(), options.inspection);
        if (dependency_package.is_error()) {
            return Result<ResolvedCompositePackage>::Error(dependency_package.status());
        }
        auto interface_match =
            package_has_interface_hash(dependency_package.value(), dependency.interface_hash);
        if (!interface_match.ok())
            return Result<ResolvedCompositePackage>::Error(interface_match.status());
        if (dependency_entry.value().package_digest != dependency.package_digest ||
            dependency_package.value().package_digest != dependency.package_digest ||
            !interface_match.value()) {
            return Result<ResolvedCompositePackage>::Error(resolver_status(
                ErrorCode::kPluginVersionMismatch,
                "installed dependency does not match the composite lock", dependency.plugin_id,
                "Install the exact dependency package and interface hash."));
        }
        dependencies.push_back(std::move(dependency_entry).value());
    }

    ResolvedCompositePackage resolved;
    resolved.inspection = options.inspection;
    resolved.plugin_store_root = options.plugin_store_root;
    resolved.entry = std::move(entry).value();
    resolved.package = std::move(package).value();
    resolved.package_spec = std::move(package_spec).value();
    resolved.root_asset = std::move(*root_asset);
    resolved.assets = std::move(assets);
    resolved.dependencies = std::move(dependencies);
    return Result<ResolvedCompositePackage>::Ok(std::move(resolved));
}

struct CompositeCompilationSession::Impl {
    using ProgramResult = Result<std::shared_ptr<const compiler::LanguageProgram>>;
    using Key = std::tuple<std::string, std::string, std::string>;
    struct Completed {
        std::shared_ptr<const compiler::LanguageProgram> program;
        std::size_t height;
    };
    types::TypeRegistry type_registry;
    compiler::CompileOptions options;
    std::set<contracts::PackageVersionKey> ancestry;
    std::map<Key, Completed> completed;
    std::size_t nodes = 0, edges = 0, analysis_bytes = 0;
    Status failure = Status::Ok();
    Impl(const types::TypeRegistry& registry, const compiler::CompileOptions& requested)
        : type_registry(registry), options(requested) {
        if (!options.analysis_deadline)
            options.analysis_deadline =
                std::chrono::steady_clock::now() +
                std::chrono::milliseconds(std::min<std::uint64_t>(options.timeout_ms, 86400000));
    }
    Status check() const {
        if (!failure.ok()) return failure;
        if (options.cancellation.is_cancelled())
            return Status::Error(ErrorCode::kCancelled, "Composite preparation cancelled");
        if (std::chrono::steady_clock::now() >= *options.analysis_deadline)
            return Status::Error(ErrorCode::kTimeout,
                                 "Composite preparation exceeded its shared deadline");
        return Status::Ok();
    }
    Status charge(const ResolvedCompositePackage& resolved) {
        const auto add = [](std::size_t& used, std::size_t amount, std::size_t limit) {
            if (used > limit || amount > limit - used) return false;
            used += amount;
            return true;
        };
        for (const auto& asset : resolved.assets) {
            const auto& graph = asset.document.graph;
            if (!add(nodes, graph.nodes.size(), options.max_nodes) ||
                !add(edges, graph.edges.size(), options.max_edges))
                return Status::Error(ErrorCode::kResourceExhausted,
                                     "Composite closure exceeds aggregate node/edge budget");
            // Charge retained indexes plus the dense analysis upper bound. This
            // ledger is cumulative across exact definitions, never per call site.
            const auto words = graph.nodes.size() / 64 + 1;
            for (const auto& node : graph.nodes) {
                if (words > options.max_analysis_bytes / 16 ||
                    !add(analysis_bytes, words * 16, options.max_analysis_bytes) ||
                    !add(analysis_bytes, 512, options.max_analysis_bytes) ||
                    !add(analysis_bytes, node.id.size(), options.max_analysis_bytes))
                    return Status::Error(ErrorCode::kResourceExhausted,
                                         "Composite closure exceeds aggregate analysis budget");
                for (const auto* pins : {&node.inputs, &node.outputs})
                    for (const auto& pin : *pins)
                        if (!add(analysis_bytes, 512, options.max_analysis_bytes) ||
                            !add(analysis_bytes, pin.id.size(), options.max_analysis_bytes))
                            return Status::Error(ErrorCode::kResourceExhausted,
                                                 "Composite pin indexes exceed analysis budget");
            }
            for (const auto& edge : graph.edges)
                if (!add(analysis_bytes, 512, options.max_analysis_bytes) ||
                    !add(analysis_bytes, edge.id.size(), options.max_analysis_bytes))
                    return Status::Error(ErrorCode::kResourceExhausted,
                                         "Composite edge indexes exceed analysis budget");
        }
        return check();
    }
    ProgramResult compile(const ResolvedCompositePackage& resolved, std::size_t depth);
};

Result<std::shared_ptr<const compiler::LanguageProgram>> CompositeCompilationSession::Impl::compile(
    const ResolvedCompositePackage& resolved, std::size_t dependency_depth) {
    const auto checked = check();
    if (!checked.ok()) return ProgramResult::Error(checked);
    if (resolved.package_spec.execution.kind != PackageExecutionKind::kBlueprintProgram ||
        !resolved.package_spec.execution.composite.has_value()) {
        return ProgramResult::Error(resolver_status(
            ErrorCode::kInvalidArgument, "resolved package is not a composite blueprint program",
            "execution.kind", "Resolve a PackageSpec v2 blueprint_program package."));
    }
    if (dependency_depth >= 16U) {
        return ProgramResult::Error(resolver_status(
            ErrorCode::kResourceExhausted, "composite package dependency depth exceeds 16",
            "execution.composite.dependencies",
            "Flatten or split the recursive composite dependency graph."));
    }
    const contracts::PackageVersionKey package_key{
        contracts::PackageId(resolved.entry.plugin_id),
        contracts::PluginVersion(resolved.entry.plugin_version)};
    if (!ancestry.insert(package_key).second) {
        return ProgramResult::Error(resolver_status(
            ErrorCode::kSchemaViolation,
            "composite package dependency cycle reaches " + package_key.diagnostic(),
            "execution.composite.dependencies", "Remove recursive composite package references."));
    }

    struct AncestorGuard {
        std::set<contracts::PackageVersionKey>& ancestry;
        contracts::PackageVersionKey key;
        ~AncestorGuard() { ancestry.erase(key); }
    } ancestor_guard{ancestry, package_key};
    const Key key{resolved.entry.plugin_id, resolved.entry.plugin_version,
                  resolved.entry.package_digest};
    if (resolved.package.package_digest != resolved.entry.package_digest)
        return ProgramResult::Error(ErrorCode::kPluginVersionMismatch,
                                    "Resolved package digest changed before compilation");
    if (const auto found = completed.find(key); found != completed.end()) {
        if (dependency_depth + found->second.height > 16)
            return ProgramResult::Error(ErrorCode::kResourceExhausted,
                                        "Reused composite closure exceeds depth 16");
        return ProgramResult::Ok(found->second.program);
    }
    if (completed.size() + ancestry.size() > 256)
        return ProgramResult::Error(ErrorCode::kResourceExhausted,
                                    "Composite closure exceeds 256 definitions");
    const auto charged = charge(resolved);
    if (!charged.ok()) return ProgramResult::Error(charged);
    std::size_t height = 1;
    struct NestedComposite {
        std::shared_ptr<const compiler::LanguageProgram> program;
        compiler::CompositeCallSite call_site;
    };
    std::vector<NestedComposite> nested_composites;
    std::set<std::string> external_call_targets;
    auto working_assets = resolved.assets;
    std::map<std::string, std::string> authored_asset_digests;
    for (const auto& asset : resolved.assets) {
        authored_asset_digests.emplace(asset.asset_id.value(), asset.document.content_digest);
    }
    for (auto& asset : working_assets) {
        if (const auto status = check(); !status.ok()) return ProgramResult::Error(status);
        bool derived_for_compilation = false;
        for (auto& node : asset.document.graph.nodes) {
            if (const auto status = check(); !status.ok()) return ProgramResult::Error(status);
            if (node.plugin_id.empty() || node.plugin_id == "openocean.builtin" ||
                node.plugin_id == "openocean.flow" || node.plugin_id == "openocean.language") {
                continue;
            }
            const auto dependency =
                std::find_if(resolved.dependencies.begin(), resolved.dependencies.end(),
                             [&](const PluginStoreEntry& entry) {
                                 return entry.plugin_id == node.plugin_id &&
                                        entry.plugin_version == node.plugin_version;
                             });
            if (dependency == resolved.dependencies.end()) continue;

            auto dependency_package = inspect_for_preparation(*dependency, resolved.inspection);
            if (dependency_package.is_error()) {
                return ProgramResult::Error(dependency_package.status());
            }
            auto dependency_spec = package_spec_from_package(dependency_package.value());
            if (dependency_spec.is_error()) {
                return ProgramResult::Error(dependency_spec.status());
            }
            if (dependency_spec.value().execution.kind != PackageExecutionKind::kBlueprintProgram) {
                continue;
            }

            RuntimeResolveOptions nested_options;
            nested_options.inspection = resolved.inspection;
            nested_options.plugin_store_root = resolved.plugin_store_root;
            nested_options.plugin_id = dependency->plugin_id;
            nested_options.plugin_version = dependency->plugin_version;
            auto nested_package = resolve_composite_package(nested_options);
            if (nested_package.is_error()) {
                return ProgramResult::Error(nested_package.status());
            }
            auto nested_program = compile(nested_package.value(), dependency_depth + 1U);
            if (nested_program.is_error()) {
                return ProgramResult::Error(nested_program.status());
            }

            const auto& nested_entry = nested_package.value().entry;
            height = std::max(height,
                              1 + completed
                                      .at(Key{nested_entry.plugin_id, nested_entry.plugin_version,
                                              nested_entry.package_digest})
                                      .height);

            node.language.kind = blueprint::LanguageNodeKind::kCall;
            node.language.target_asset_id = nested_package.value().root_asset.asset_id.value();
            external_call_targets.insert(node.language.target_asset_id);
            derived_for_compilation = true;

            const auto& nested_spec = *nested_package.value().package_spec.execution.composite;
            auto locked_values = nlohmann::json::array();
            for (const auto& locked : nested_spec.dependencies)
                locked_values.push_back({{"plugin_id", locked.plugin_id},
                                         {"version", locked.version},
                                         {"package_digest", locked.package_digest},
                                         {"interface_hash", locked.interface_hash}});
            std::sort(locked_values.begin(), locked_values.end(),
                      [](const auto& lhs, const auto& rhs) {
                          return std::tie(lhs.at("plugin_id"), lhs.at("version")) <
                                 std::tie(rhs.at("plugin_id"), rhs.at("version"));
                      });
            auto lock_digest =
                identity::fingerprint_value("openocean.compiled_dependency_lock.v3", locked_values);
            if (!lock_digest.ok()) return ProgramResult::Error(lock_digest.status());
            nested_composites.push_back(NestedComposite{
                .program = std::move(nested_program).value(),
                .call_site =
                    compiler::CompositeCallSite{
                        .node_id = node.id,
                        .plugin_id = dependency->plugin_id,
                        .plugin_version = dependency->plugin_version,
                        .package_digest = dependency->package_digest,
                        .root_asset_id = node.language.target_asset_id,
                        .dependency_lock_digest = lock_digest.value().to_hex(),
                        .dependencies = compiled_dependency_facts(nested_spec.dependencies),
                        .max_call_depth = nested_spec.max_call_depth,
                        .asset_id = asset.asset_id.value(),
                    },
            });
        }
        if (derived_for_compilation) {
            const auto refreshed = asset.document.refresh_content_digest();
            if (!refreshed.ok()) {
                return ProgramResult::Error(refreshed);
            }
        }
    }

    const auto working_root = std::find_if(
        working_assets.begin(), working_assets.end(),
        [&](const auto& asset) { return asset.asset_id == resolved.root_asset.asset_id; });
    if (working_root == working_assets.end()) {
        return ProgramResult::Error(resolver_status(
            ErrorCode::kCacheCorrupt, "composite working asset closure lost its root asset",
            "execution.composite.root_asset_id",
            "Reject the package and rebuild its asset closure."));
    }
    project::AssetRegistry registry;
    std::map<project::AssetId, project::BlueprintAsset> packaged_assets;
    const auto& composite = *resolved.package_spec.execution.composite;
    const auto& declared_assets = composite.assets;
    for (const auto& asset : working_assets) {
        const auto declared = std::find_if(
            declared_assets.begin(), declared_assets.end(),
            [&](const auto& value) { return value.asset_id == asset.asset_id.value(); });
        project::AssetRegistryEntry registry_entry;
        registry_entry.asset_id = asset.asset_id;
        registry_entry.relative_path =
            declared == declared_assets.end() ? composite.root_asset_path : declared->asset_path;
        registry_entry.asset_type = asset.asset_type;
        registry_entry.document_digest = asset.document.content_digest;
        registry_entry.revision = asset.document.revision;
        for (const auto& dependency : asset.dependencies) {
            registry_entry.dependencies.push_back(dependency.asset_id);
        }
        auto inserted = registry.insert(std::move(registry_entry));
        if (!inserted.ok()) {
            return ProgramResult::Error(std::move(inserted));
        }
        packaged_assets.emplace(asset.asset_id, asset);
    }

    auto effective_options = options;
    const auto append_payload_schemas = [&](const PluginPackageSpec& package_spec) {
        for (const auto& payload : package_spec.plugin.export_result.payloads) {
            const auto duplicate = std::any_of(
                effective_options.payload_schemas.begin(), effective_options.payload_schemas.end(),
                [&](const contracts::PayloadSchema& schema) {
                    return schema.schema_id == payload.schema.schema_id &&
                           schema.schema_version == payload.schema.schema_version;
                });
            if (!duplicate) effective_options.payload_schemas.push_back(payload.schema);
        }
    };
    append_payload_schemas(resolved.package_spec);
    for (const auto& dependency : resolved.dependencies) {
        auto dependency_package = inspect_for_preparation(dependency, resolved.inspection);
        if (dependency_package.is_error()) {
            return ProgramResult::Error(dependency_package.status());
        }
        auto dependency_spec = package_spec_from_package(dependency_package.value());
        if (dependency_spec.ok()) append_payload_schemas(dependency_spec.value());
    }
    if (!effective_options.payload_schemas.empty()) {
        effective_options.enforce_payload_contracts = true;
    }

    compiler::BlueprintProgramCompiler compiler(type_registry);
    auto compiled = compiler.compile(
        *working_root, registry,
        [&](const project::AssetId& asset_id) -> Result<project::BlueprintAsset> {
            const auto found = packaged_assets.find(asset_id);
            if (found != packaged_assets.end()) {
                return Result<project::BlueprintAsset>::Ok(found->second);
            }
            return Result<project::BlueprintAsset>::Error(resolver_status(
                ErrorCode::kPluginNotFound,
                "composite package references an unpackaged Blueprint asset", asset_id.value(),
                "Include every callable Blueprint asset in the composite package."));
        },
        effective_options, external_call_targets);
    if (!compiled.ok() || !compiled.plan.has_value()) {
        if (!compiled.diagnostics.empty()) {
            const auto& diagnostic = compiled.diagnostics.front();
            return ProgramResult::Error(Status::Error(
                ErrorCode::kSchemaViolation, diagnostic.message, "plugin_runtime_resolver",
                diagnostic.node_id, diagnostic.pin_id, diagnostic.field_path,
                diagnostic.suggestion.empty() ? "Fix the composite Blueprint before packaging it."
                                              : diagnostic.suggestion));
        }
        return ProgramResult::Error(resolver_status(
            ErrorCode::kSchemaViolation, "composite Blueprint compilation failed",
            "blueprint_program", "Fix the composite Blueprint before packaging it."));
    }

    compiler::CompiledCallable callable;
    callable.asset_id = working_root->asset_id.value();
    callable.asset_digest = authored_asset_digests.at(callable.asset_id);
    callable.signature = working_root->language.callable;
    callable.nodes = compiled.plan->nodes;
    callable.edges = compiled.plan->edges;
    callable.topological_order = compiled.plan->topological_order;
    callable.state_cells = working_root->language.state_cells;
    callable.execution_model = compiled.plan->execution_model;
    callable.control_flow = compiled.plan->control_flow;
    callable.node_payloads = working_root->document.node_payloads;

    callable.max_call_depth = composite.max_call_depth;
    for (const auto& binding : composite.public_bindings) {
        if (binding.internal_asset_id != callable.asset_id) {
            return ProgramResult::Error(
                resolver_status(ErrorCode::kMissingDependency,
                                "public binding targets an asset not packaged with the composite",
                                binding.public_pin_id,
                                "Bind v1 composite public ports to the packaged root asset."));
        }
        const auto node = std::find_if(callable.nodes.begin(), callable.nodes.end(),
                                       [&](const compiler::PlanNode& item) {
                                           return item.node_id == binding.internal_node_id;
                                       });
        if (node == callable.nodes.end()) {
            return ProgramResult::Error(resolver_status(
                ErrorCode::kFieldMissing, "public binding targets a missing internal node",
                binding.public_pin_id,
                "Re-export public bindings from the current Blueprint graph."));
        }
        const auto expected_direction = binding.direction == CompositePortDirection::kInput
                                            ? blueprint::PinDirection::kOutput
                                            : blueprint::PinDirection::kInput;
        const auto& pins =
            expected_direction == blueprint::PinDirection::kInput ? node->inputs : node->outputs;
        const auto pin =
            std::find_if(pins.begin(), pins.end(), [&](const compiler::PlanPinContract& item) {
                return item.pin_id == binding.internal_pin_id;
            });
        const auto expected_kind =
            binding.kind == CompositePortKind::kExec
                ? blueprint::PinKind::kExec
                : (binding.kind == CompositePortKind::kEvent ? blueprint::PinKind::kEvent
                                                             : blueprint::PinKind::kData);
        if (pin == pins.end() || pin->kind != expected_kind ||
            (expected_kind == blueprint::PinKind::kData &&
             (pin->schema_id != binding.schema_id || pin->type_id != binding.type_id))) {
            return ProgramResult::Error(resolver_status(
                ErrorCode::kTypeMismatch, "public binding does not match the internal pin contract",
                binding.public_pin_id, "Regenerate public ports from the compiled internal pin."));
        }
        callable.public_bindings.push_back(compiler::CompiledCallablePortBinding{
            .public_pin_id = binding.public_pin_id,
            .direction = binding.direction == CompositePortDirection::kInput
                             ? blueprint::PinDirection::kInput
                             : blueprint::PinDirection::kOutput,
            .kind = expected_kind,
            .schema_id = binding.schema_id,
            .type_id = binding.type_id,
            .internal_node_id = binding.internal_node_id,
            .internal_pin_id = binding.internal_pin_id,
            .field_path = {},
            .path =
                [&] {
                    if (binding.path) return *binding.path;
                    auto parsed = core::FieldPath::parse_legacy_dot(binding.field_path);
                    if (!parsed.ok()) throw std::invalid_argument(parsed.status().message());
                    return std::move(parsed).value();
                }(),
        });
    }
    auto program = std::move(compiled.plan->language);
    for (auto& compiled_callable : program.callables) {
        const auto authored = authored_asset_digests.find(compiled_callable.asset_id);
        if (authored != authored_asset_digests.end()) {
            compiled_callable.asset_digest = authored->second;
        }
    }
    program.callables.push_back(std::move(callable));
    for (auto& nested : nested_composites) {
        for (auto& nested_callable : nested.program->callables) {
            const auto duplicate = std::find_if(
                program.callables.begin(), program.callables.end(), [&](const auto& existing) {
                    return existing.asset_id == nested_callable.asset_id;
                });
            if (duplicate != program.callables.end()) {
                if (duplicate->asset_digest != nested_callable.asset_digest ||
                    duplicate->public_bindings != nested_callable.public_bindings) {
                    return ProgramResult::Error(resolver_status(
                        ErrorCode::kPluginVersionMismatch,
                        "recursive composite AssetId resolves to conflicting facts",
                        nested_callable.asset_id,
                        "Assign immutable unique AssetIds to composite Blueprint assets."));
                }
            } else {
                program.callables.push_back(std::move(nested_callable));
            }
        }
        program.call_sites.insert(program.call_sites.end(),
                                  std::make_move_iterator(nested.program->call_sites.begin()),
                                  std::make_move_iterator(nested.program->call_sites.end()));
        program.composite_call_sites.insert(
            program.composite_call_sites.end(),
            std::make_move_iterator(nested.program->composite_call_sites.begin()),
            std::make_move_iterator(nested.program->composite_call_sites.end()));
        program.composite_call_sites.push_back(std::move(nested.call_site));
        for (auto& binding : nested.program->interface_bindings) {
            if (std::find(program.interface_bindings.begin(), program.interface_bindings.end(),
                          binding) == program.interface_bindings.end()) {
                program.interface_bindings.push_back(std::move(binding));
            }
        }
    }
    std::sort(program.callables.begin(), program.callables.end(),
              [](const auto& lhs, const auto& rhs) { return lhs.asset_id < rhs.asset_id; });
    std::sort(program.composite_call_sites.begin(), program.composite_call_sites.end(),
              [](const auto& lhs, const auto& rhs) { return lhs.node_id < rhs.node_id; });
    auto program_digest = identity::fingerprint_language_program(program);
    if (!program_digest.ok()) return ProgramResult::Error(program_digest.status());
    program.digest = program_digest.value().to_hex();
    if (const auto status = check(); !status.ok()) return ProgramResult::Error(status);
    auto immutable = std::make_shared<const compiler::LanguageProgram>(std::move(program));
    completed.emplace(key, Completed{immutable, height});
    return ProgramResult::Ok(std::move(immutable));
}

CompositeCompilationSession::CompositeCompilationSession(const types::TypeRegistry& registry,
                                                         const compiler::CompileOptions& options)
    : impl_(std::make_unique<Impl>(registry, options)) {}
CompositeCompilationSession::~CompositeCompilationSession() = default;
Result<std::shared_ptr<const compiler::LanguageProgram>> CompositeCompilationSession::compile(
    const ResolvedCompositePackage& resolved) {
    auto result = impl_->compile(resolved, 0);
    if (!result.ok()) impl_->failure = result.status();
    return result;
}
Result<compiler::LanguageProgram> compile_composite_program(
    const ResolvedCompositePackage& resolved, const types::TypeRegistry& type_registry,
    const compiler::CompileOptions& options) {
    CompositeCompilationSession session(type_registry, options);
    auto result = session.compile(resolved);
    if (!result.ok()) return Result<compiler::LanguageProgram>::Error(result.status());
    return Result<compiler::LanguageProgram>::Ok(*result.value());
}

Result<compiler::CompiledCallable> compile_composite_callable(
    const ResolvedCompositePackage& resolved, const types::TypeRegistry& type_registry,
    const compiler::CompileOptions& options) {
    auto program = compile_composite_program(resolved, type_registry, options);
    if (program.is_error()) {
        return Result<compiler::CompiledCallable>::Error(program.status());
    }
    const auto found =
        std::find_if(program.value().callables.begin(), program.value().callables.end(),
                     [&](const compiler::CompiledCallable& callable) {
                         return callable.asset_id == resolved.root_asset.asset_id.value();
                     });
    if (found == program.value().callables.end()) {
        return Result<compiler::CompiledCallable>::Error(resolver_status(
            ErrorCode::kCacheCorrupt, "compiled composite program is missing its root callable",
            "language.callables", "Reject the package and rebuild its Blueprint asset closure."));
    }
    return Result<compiler::CompiledCallable>::Ok(*found);
}

Result<ResolvedCommandRuntime> resolve_command_runtime(const RuntimeResolveOptions& options,
                                                       const std::string& manifest_node_id) {
    auto entry =
        find_installed_plugin(options.plugin_store_root, options.plugin_id, options.plugin_version);
    if (entry.is_error()) return Result<ResolvedCommandRuntime>::Error(entry.status());
    auto package = inspect_for_preparation(entry.value(), options.inspection);
    if (package.is_error()) return Result<ResolvedCommandRuntime>::Error(package.status());
    auto package_spec = package_spec_from_package(package.value());
    if (package_spec.is_error())
        return Result<ResolvedCommandRuntime>::Error(package_spec.status());
    if (package_spec.value().execution.kind != PackageExecutionKind::kGenericCli) {
        return Result<ResolvedCommandRuntime>::Error(resolver_status(
            ErrorCode::kInvalidArgument, "package is not a generic CLI plugin", "execution.kind",
            "Resolve native workers through the process worker runtime."));
    }
    auto stub = find_command_stub_json(package.value(), manifest_node_id);
    if (stub.is_error()) return Result<ResolvedCommandRuntime>::Error(stub.status());
    auto executable = resolve_installed_executable(entry.value().install_root, stub.value());
    if (executable.is_error()) return Result<ResolvedCommandRuntime>::Error(executable.status());
    const auto node_json = stub.value().value("node", Json::object());
    const auto resolved_manifest_node_id = node_json.value("id", std::string{});
    if (resolved_manifest_node_id.empty()) {
        return Result<ResolvedCommandRuntime>::Error(
            resolver_status(ErrorCode::kFieldMissing, "command stub node id is missing",
                            "stubs/command[].node.id", "Regenerate the package descriptor."));
    }
    const auto staging = stub.value().value("staging", Json::object());
    command::CommandSpec command_spec;
    command_spec.executable = executable.value();
    command_spec.arguments = stub.value().value("arguments", std::vector<std::string>{});
    command_spec.staging_root = options.process_root / "command";
    command_spec.input_file = staging.value("input_file", std::string{"input.json"});
    command_spec.output_file = staging.value("output_file", std::string{"output.json"});
    command_spec.output_pin_id = "output";
    command_spec.cache_identity =
        stub.value().value("cache_identity_hint", entry.value().package_digest);
    const auto timeout_ms = stub.value().value("timeout_ms", std::uint64_t{30000});
    if (timeout_ms > static_cast<std::uint64_t>(std::numeric_limits<long long>::max())) {
        return Result<ResolvedCommandRuntime>::Error(
            resolver_status(ErrorCode::kInvalidArgument, "command timeout is out of range",
                            "timeout_ms", "Use a timeout no larger than 24 hours."));
    }
    command_spec.timeout = std::chrono::milliseconds{static_cast<long long>(timeout_ms)};
    command_spec.max_stdout_bytes =
        stub.value().value("max_stdout_bytes", std::size_t{std::size_t{1024U} * 1024U});
    command_spec.max_stderr_bytes =
        stub.value().value("max_stderr_bytes", std::size_t{std::size_t{256U} * 1024U});
    command_spec.require_json_input = staging.value("require_json_input", true);
    command_spec.require_json_output = staging.value("require_json_output", true);
    command_spec.input_via_stdin = staging.value("input_via_stdin", false);
    command_spec.output_from_stdout = staging.value("output_from_stdout", false);
    auto status = command::validate_command_spec(command_spec);
    if (!status.ok()) return Result<ResolvedCommandRuntime>::Error(std::move(status));
    return Result<ResolvedCommandRuntime>::Ok(
        ResolvedCommandRuntime{std::move(entry).value(), std::move(package).value(),
                               resolved_manifest_node_id, std::move(command_spec)});
}

Result<blueprint::Graph> load_installed_sample_graph(const fs::path& plugin_store_root,
                                                     const std::string& plugin_id,
                                                     const std::string& plugin_version) {
    auto entry = find_installed_plugin(plugin_store_root, plugin_id, plugin_version);
    if (entry.is_error()) return Result<blueprint::Graph>::Error(entry.status());

    auto text = read_file_limited(entry.value().install_root / "samples" / "graph.json",
                                  kMaxResolverJsonBytes, "samples/graph.json");
    if (text.is_error()) return Result<blueprint::Graph>::Error(text.status());

    auto decoded_raw = io::parse_json(text.value(), {.max_bytes = kMaxResolverJsonBytes});
    if (!decoded_raw.ok()) return Result<blueprint::Graph>::Error(decoded_raw.status());
    Json raw = std::move(decoded_raw).value();
    if (!raw.is_object()) {
        return Result<blueprint::Graph>::Error(
            resolver_status(ErrorCode::kJsonSyntax, "sample graph JSON is invalid",
                            "samples/graph.json", "Regenerate the package sample graph."));
    }
    if (!raw.contains("id") && raw.contains("graph_id")) {
        raw["id"] = raw.value("graph_id", std::string{});
    }
    return blueprint::Graph::from_json_value(raw);
}

Result<runtime::RunContext::DataPayload> load_installed_sample_payload(
    const fs::path& plugin_store_root, const std::string& plugin_id,
    const std::string& plugin_version) {
    auto entry = find_installed_plugin(plugin_store_root, plugin_id, plugin_version);
    if (entry.is_error()) {
        return Result<runtime::RunContext::DataPayload>::Error(entry.status());
    }

    auto text = read_file_limited(entry.value().install_root / "samples" / "input.json",
                                  kMaxResolverJsonBytes, "samples/input.json");
    if (text.is_error()) return Result<runtime::RunContext::DataPayload>::Error(text.status());

    auto decoded = io::parse_json(text.value(), {.max_bytes = kMaxResolverJsonBytes});
    if (!decoded.ok()) return Result<runtime::RunContext::DataPayload>::Error(decoded.status());
    const auto& parsed = decoded.value();
    if (!parsed.is_object()) {
        return Result<runtime::RunContext::DataPayload>::Error(
            resolver_status(ErrorCode::kJsonSyntax, "sample input JSON is invalid",
                            "samples/input.json", "Regenerate the package sample input."));
    }
    auto payload_text = parsed.dump();
    return Result<runtime::RunContext::DataPayload>::Ok(
        runtime::RunContext::DataPayload(payload_text.begin(), payload_text.end()));
}

Status patch_graph_node_for_runtime(blueprint::Graph& graph, const PluginManifest& manifest,
                                    const process::ProtocolWorkerRuntimeSpec& spec,
                                    const std::string& fallback_node_id) {
    if (graph.id.empty()) {
        return resolver_status(ErrorCode::kInvalidArgument, "graph id is empty", "graph.id",
                               "Provide a stable graph id before running.");
    }
    if (graph.nodes.empty()) {
        return resolver_status(ErrorCode::kInvalidArgument, "graph contains no nodes",
                               "graph.nodes", "Add at least one process worker node.");
    }

    const auto* manifest_node = manifest.find_node(spec.pool_key.manifest_node_id);
    if (manifest_node == nullptr) {
        return resolver_status(
            ErrorCode::kPluginError, "manifest node from process stub is not present in manifest",
            "manifest.nodes", "Regenerate the package so manifest and process stub agree.");
    }

    bool patched = false;
    for (auto& node : graph.nodes) {
        if (node.manifest_node_id != spec.pool_key.manifest_node_id &&
            node.id != fallback_node_id && node.plugin_id != spec.pool_key.plugin_id) {
            continue;
        }
        node.manifest_node_id = spec.pool_key.manifest_node_id;
        node.display_name =
            node.display_name.empty() ? manifest_node->display_name : node.display_name;
        node.plugin_id = spec.pool_key.plugin_id;
        node.plugin_version = spec.pool_key.plugin_version;
        node.abi_version = spec.pool_key.abi_version;
        node.contract_version = 1;
        node.adapter_id = process::protocol_worker_effective_cache_identity(spec.pool_key);
        node.adapter_version = spec.pool_key.protocol_version;
        if (node.input_mode.empty()) node.input_mode = "memory";
        if (node.streaming_mode.empty()) node.streaming_mode = "none";

        if (node.inputs.empty() && !manifest_node->input_schemas.empty()) {
            node.inputs.push_back(make_graph_pin("input", blueprint::PinDirection::kInput,
                                                 manifest_node->input_schemas.front()));
        }
        if (!node.inputs.empty()) {
            node.inputs.front().id = "input";
            node.inputs.front().direction = blueprint::PinDirection::kInput;
            node.inputs.front().kind = blueprint::PinKind::kData;
            if (node.inputs.front().schema_id.empty() && !manifest_node->input_schemas.empty()) {
                node.inputs.front().schema_id = manifest_node->input_schemas.front();
            }
            if (node.inputs.front().type_id.empty()) {
                node.inputs.front().type_id = node.inputs.front().schema_id + ".payload";
            }
        }

        if (node.outputs.empty() && !manifest_node->output_schemas.empty()) {
            node.outputs.push_back(make_graph_pin("output", blueprint::PinDirection::kOutput,
                                                  manifest_node->output_schemas.front()));
        }
        if (!node.outputs.empty()) {
            node.outputs.front().id = "output";
            node.outputs.front().direction = blueprint::PinDirection::kOutput;
            node.outputs.front().kind = blueprint::PinKind::kData;
            if (node.outputs.front().schema_id.empty() && !manifest_node->output_schemas.empty()) {
                node.outputs.front().schema_id = manifest_node->output_schemas.front();
            }
            if (node.outputs.front().type_id.empty()) {
                node.outputs.front().type_id = node.outputs.front().schema_id + ".payload";
            }
        }
        patched = true;
    }

    if (!patched) {
        return resolver_status(ErrorCode::kPluginNotFound, "graph has no node for installed plugin",
                               "graph.nodes",
                               "Add a node matching the installed plugin manifest_node_id.");
    }
    return Status::Ok();
}

Status patch_graph_node_for_command_runtime(blueprint::Graph& graph, const PluginManifest& manifest,
                                            const ResolvedCommandRuntime& resolved,
                                            const std::string& fallback_node_id) {
    const auto* manifest_node = manifest.find_node(resolved.manifest_node_id);
    if (manifest_node == nullptr) {
        return resolver_status(ErrorCode::kPluginError,
                               "command stub node is not present in manifest", "manifest.nodes",
                               "Regenerate the package.");
    }
    bool patched = false;
    for (auto& node : graph.nodes) {
        if (node.manifest_node_id != resolved.manifest_node_id && node.id != fallback_node_id &&
            node.plugin_id != resolved.entry.plugin_id) {
            continue;
        }
        node.manifest_node_id = resolved.manifest_node_id;
        node.display_name =
            node.display_name.empty() ? manifest_node->display_name : node.display_name;
        node.plugin_id = resolved.entry.plugin_id;
        node.plugin_version = resolved.entry.plugin_version;
        node.abi_version = resolved.entry.abi_version;
        node.contract_version = 1;
        node.adapter_id = resolved.spec.cache_identity;
        node.adapter_version = "openocean.command_runtime.v1";
        if (node.inputs.empty() && !manifest_node->input_schemas.empty()) {
            node.inputs.push_back(make_graph_pin("input", blueprint::PinDirection::kInput,
                                                 manifest_node->input_schemas.front()));
        }
        if (node.outputs.empty() && !manifest_node->output_schemas.empty()) {
            node.outputs.push_back(make_graph_pin("output", blueprint::PinDirection::kOutput,
                                                  manifest_node->output_schemas.front()));
        }
        patched = true;
    }
    if (!patched) {
        return resolver_status(ErrorCode::kPluginNotFound,
                               "graph has no node for installed command plugin", "graph.nodes",
                               "Add a matching node template before running.");
    }
    return Status::Ok();
}

Status patch_plan_node_for_runtime(compiler::PlanNode& node, const PluginManifest& manifest,
                                   const process::ProtocolWorkerRuntimeSpec& spec) {
    if (manifest.find_node(spec.pool_key.manifest_node_id) == nullptr) {
        return resolver_status(
            ErrorCode::kPluginError, "process runtime node is absent from the installed manifest",
            "manifest.nodes", "Rebuild the package so its process stub and manifest agree.");
    }
    if (node.plugin_id != spec.pool_key.plugin_id ||
        node.plugin_version != spec.pool_key.plugin_version ||
        node.manifest_node_id != spec.pool_key.manifest_node_id) {
        return resolver_status(ErrorCode::kPluginVersionMismatch,
                               "compiled process node does not match the exact installed package",
                               "language.callables[].nodes",
                               "Rebuild the composite package against its exact dependency lock.");
    }
    node.abi_version = spec.pool_key.abi_version;
    node.contract_version = 1;
    node.adapter_id = process::protocol_worker_effective_cache_identity(spec.pool_key);
    node.adapter_version = spec.pool_key.protocol_version;
    if (node.input_mode.empty()) node.input_mode = "memory";
    if (node.streaming_mode.empty()) node.streaming_mode = "none";
    return Status::Ok();
}

Status patch_plan_node_for_command_runtime(compiler::PlanNode& node, const PluginManifest& manifest,
                                           const ResolvedCommandRuntime& resolved) {
    if (manifest.find_node(resolved.manifest_node_id) == nullptr) {
        return resolver_status(
            ErrorCode::kPluginError, "command runtime node is absent from the installed manifest",
            "manifest.nodes", "Rebuild the package so its command stub and manifest agree.");
    }
    if (node.plugin_id != resolved.entry.plugin_id ||
        node.plugin_version != resolved.entry.plugin_version ||
        node.manifest_node_id != resolved.manifest_node_id) {
        return resolver_status(ErrorCode::kPluginVersionMismatch,
                               "compiled command node does not match the exact installed package",
                               "language.callables[].nodes",
                               "Rebuild the composite package against its exact dependency lock.");
    }
    node.abi_version = resolved.entry.abi_version;
    node.contract_version = 1;
    node.adapter_id = resolved.spec.cache_identity;
    node.adapter_version = "openocean.command_runtime.v1";
    return Status::Ok();
}

compiler::CompileOptions relaxed_runtime_compile_options(std::string plan_id_prefix) {
    compiler::CompileOptions options;
    options.require_registered_pin_types = false;
    options.require_external_input_adapters = false;
    options.enforce_streaming_contracts = false;
    options.enforce_payload_contracts = false;
    options.plan_id_prefix = std::move(plan_id_prefix);
    return options;
}

}  // namespace openocean::plugin
