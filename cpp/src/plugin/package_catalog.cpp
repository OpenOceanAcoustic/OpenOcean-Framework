#include "openocean/plugin/package_catalog.hpp"

#include <algorithm>

#include "openocean/io/json.hpp"
#include "openocean/io/path_encoding.hpp"
#include "openocean/io/read_text_file.hpp"
namespace openocean::plugin {
namespace {
using Json = nlohmann::ordered_json;
namespace fs = std::filesystem;
constexpr std::size_t kMaxResolverJsonBytes = 32U * 1024U * 1024U;
[[nodiscard]] Result<Json> read_registry_json(const fs::path& store_root) {
    auto text = io::read_text_file_bounded(store_root / "registry.json", kMaxResolverJsonBytes);
    if (text.is_error()) return Result<Json>::Error(text.status());

    auto decoded_registry = io::parse_json(text.value(), {.max_bytes = kMaxResolverJsonBytes});
    if (!decoded_registry.ok()) return Result<Json>::Error(decoded_registry.status());
    Json registry = std::move(decoded_registry).value();
    if (!registry.is_object() ||
        registry.value("format", std::string{}) != "openocean.plugin_store.v1" ||
        !registry.contains("packages") || !registry["packages"].is_array()) {
        return Result<Json>::Error(
            Status::Error(ErrorCode::kJsonSyntax, "plugin store registry is invalid"));
    }
    return Result<Json>::Ok(registry);
}

[[nodiscard]] PluginStoreEntry entry_from_json(const fs::path& store_root, const Json& entry) {
    PluginStoreEntry out;
    out.plugin_id = entry.value("plugin_id", std::string{});
    out.plugin_version = entry.value("plugin_version", std::string{});
    out.abi_version = entry.value("abi_version", std::string{});
    out.package_digest = entry.value("package_digest", std::string{});
    out.install_root = io::path_from_utf8(entry.value("install_root", std::string{}));
    if (out.install_root.is_relative()) out.install_root = store_root / out.install_root;
    out.generation = entry.value("generation", std::uint64_t{1});
    if (out.generation == 0) out.generation = 1;
    return out;
}

}  // namespace
Result<std::vector<PluginStoreEntry>> list_installed_plugins(const fs::path& plugin_store_root) {
    auto registry = read_registry_json(plugin_store_root);
    if (registry.is_error()) {
        return Result<std::vector<PluginStoreEntry>>::Error(registry.status());
    }

    std::vector<PluginStoreEntry> entries;
    for (const auto& entry : registry.value()["packages"]) {
        try {
            if (!entry.is_object())
                throw std::invalid_argument("Registry package entry must be an object");
            auto decoded = entry_from_json(plugin_store_root, entry);
            if (decoded.plugin_id.empty() || decoded.plugin_version.empty() ||
                decoded.package_digest.empty() || decoded.install_root.empty())
                throw std::invalid_argument("Registry package identity is incomplete");
            entries.push_back(std::move(decoded));
        } catch (const std::exception& error) {
            PluginStoreEntry invalid;
            if (entry.is_object()) {
                if (entry.contains("plugin_id") && entry["plugin_id"].is_string())
                    invalid.plugin_id = entry["plugin_id"].get<std::string>();
                if (entry.contains("plugin_version") && entry["plugin_version"].is_string())
                    invalid.plugin_version = entry["plugin_version"].get<std::string>();
            }
            invalid.discovery_status = Status::Error(ErrorCode::kSchemaViolation, error.what());
            entries.push_back(std::move(invalid));
        }
    }
    std::map<std::pair<std::string, std::string>, std::size_t> identities;
    for (std::size_t index = 0; index < entries.size(); ++index) {
        auto& entry = entries[index];
        if (entry.plugin_id.empty() || entry.plugin_version.empty()) continue;
        const auto [found, inserted] =
            identities.emplace(std::pair{entry.plugin_id, entry.plugin_version}, index);
        if (!inserted) {
            auto status =
                Status::Error(ErrorCode::kSchemaViolation, "duplicate registry plugin identity");
            entry.discovery_status = status;
            entries[found->second].discovery_status = std::move(status);
        }
    }
    return Result<std::vector<PluginStoreEntry>>::Ok(std::move(entries));
}

Result<ApkgPackage> PackageInspectionSession::runtime_description(const PluginStoreEntry& entry) {
    if (!entry.discovery_status.ok()) return Result<ApkgPackage>::Error(entry.discovery_status);
    const Key key{entry.install_root.lexically_normal(), entry.plugin_id, entry.plugin_version,
                  entry.package_digest, entry.generation};
    if (auto found = packages_.find(key); found != packages_.end())
        return Result<ApkgPackage>::Ok(found->second);
    auto inspected = inspect_apkg_package(entry.install_root);
    if (!inspected.ok()) return inspected;
    auto package = std::move(inspected).value();
    if (package.manifest.plugin_id != entry.plugin_id ||
        package.manifest.version != entry.plugin_version ||
        package.package_digest != entry.package_digest)
        return Result<ApkgPackage>::Error(ErrorCode::kCacheCorrupt,
                                          "prepared package differs from exact registry lock");
    std::erase_if(package.files, [](const auto& file) {
        switch (file.kind) {
            case GeneratedFileKind::kPackageMetadata:
            case GeneratedFileKind::kPackageSpec:
            case GeneratedFileKind::kManifestJson:
            case GeneratedFileKind::kSchemaJson:
            case GeneratedFileKind::kInterfaceJson:
            case GeneratedFileKind::kCommandStub:
            case GeneratedFileKind::kProcessWorkerStub:
            case GeneratedFileKind::kBlueprintAsset:
            case GeneratedFileKind::kDependencyLock:
                return false;
            default:
                return true;
        }
    });
    std::size_t resident = 0;
    for (const auto& file : package.files) {
        if (file.content.size() > max_bytes_ - std::min(max_bytes_, bytes_ + resident))
            return Result<ApkgPackage>::Error(
                ErrorCode::kResourceExhausted,
                "run preparation metadata exceeds PerformancePolicy.metadata_cache_bytes");
        resident += file.content.size();
    }
    packages_.emplace(key, package);
    bytes_ += resident;
    return Result<ApkgPackage>::Ok(std::move(package));
}

PackageInspectionSession::CatalogSnapshot PackageInspectionSession::catalog_snapshot() const {
    CatalogSnapshot snapshot;
    snapshot.identity = nlohmann::json::array();
    snapshot.packages.reserve(packages_.size());
    for (const auto& [key, package] : packages_) {
        const auto& [root, plugin_id, version, digest, generation] = key;
        snapshot.identity.push_back(
            {root.generic_string(), plugin_id, version, digest, generation});
        snapshot.packages.emplace_back(std::cref(package));
    }
    return snapshot;
}
Result<ApkgPackage> inspect_for_preparation(
    const PluginStoreEntry& entry, const std::shared_ptr<PackageInspectionSession>& session) {
    return session ? session->runtime_description(entry) : inspect_apkg_package(entry.install_root);
}

void PackageCatalog::invalidate() {
    std::lock_guard refresh(refresh_mutex_);
    std::lock_guard lock(mutex_);
    current_.reset();
}
Result<std::shared_ptr<const PackageCatalogSnapshot>> PackageCatalog::snapshot() const {
    {
        std::lock_guard lock(mutex_);
        if (current_) return Result<std::shared_ptr<const PackageCatalogSnapshot>>::Ok(current_);
    }
    auto listed = list_installed_plugins(root_);
    if (!listed.ok() && listed.status().code() != ErrorCode::kFileNotFound)
        return Result<std::shared_ptr<const PackageCatalogSnapshot>>::Error(listed.status());
    auto identity = nlohmann::json::array();
    if (listed.ok())
        for (const auto& entry : listed.value())
            identity.push_back({entry.plugin_id, entry.plugin_version, entry.package_digest,
                                entry.generation, entry.install_root.generic_string(),
                                entry.discovery_status.message()});
    std::sort(identity.begin(), identity.end());
    {
        std::lock_guard lock(mutex_);
        if (current_ && current_->identity == identity)
            return Result<std::shared_ptr<const PackageCatalogSnapshot>>::Ok(current_);
    }
    // Cold generation construction has its own gate. Never hold the snapshot
    // publication lock while reading or checking package files.
    std::lock_guard refresh(refresh_mutex_);
    {
        std::lock_guard lock(mutex_);
        if (current_ && current_->identity == identity)
            return Result<std::shared_ptr<const PackageCatalogSnapshot>>::Ok(current_);
    }
    auto next = std::make_shared<PackageCatalogSnapshot>();
    next->identity = std::move(identity);
    if (listed.ok())
        for (const auto& entry : listed.value()) {
            if (!entry.discovery_status.ok()) {
                next->diagnostics.push_back(
                    {entry.plugin_id, entry.plugin_version, entry.discovery_status});
                continue;
            }
            auto inspected = inspect_apkg_package(entry.install_root);
            if (!inspected.ok()) {
                next->diagnostics.push_back(
                    {entry.plugin_id, entry.plugin_version, inspected.status()});
                continue;
            }
            auto package = std::move(inspected).value();
            if (package.manifest.plugin_id != entry.plugin_id ||
                package.manifest.version != entry.plugin_version ||
                package.package_digest != entry.package_digest) {
                next->diagnostics.push_back(
                    {entry.plugin_id, entry.plugin_version,
                     Status::Error(ErrorCode::kCacheCorrupt,
                                   "installed package differs from registry identity")});
                continue;
            }
            // Drop runtime executables, source and samples after integrity verification.
            std::erase_if(package.files, [](const auto& file) {
                const auto name = file.relative_path.generic_string();
                return !(
                    name == "package.json" || name == "manifest.json" ||
                    name == "package-spec.json" || name.starts_with("interfaces/") ||
                    name.starts_with("schemas/") ||
                    (name.starts_with("editor/") && file.relative_path.extension() == ".json"));
            });
            for (const auto& file : package.files) {
                if (file.content.size() > max_bytes_ - std::min(max_bytes_, next->resident_bytes))
                    return Result<std::shared_ptr<const PackageCatalogSnapshot>>::Error(
                        ErrorCode::kResourceExhausted,
                        "Package metadata exceeds PerformancePolicy.metadata_cache_bytes; adjust "
                        "the configured policy");
                next->resident_bytes += file.content.size();
            }
            next->packages.push_back(std::move(package));
        }
    {
        std::lock_guard lock(mutex_);
        current_ = next;
    }
    return Result<std::shared_ptr<const PackageCatalogSnapshot>>::Ok(std::move(next));
}
Result<nlohmann::json> PackageCatalog::editor_description(std::string_view id,
                                                          std::string_view version) const try {
    auto view = snapshot();
    if (!view.ok()) return Result<nlohmann::json>::Error(view.status());
    for (const auto& diagnostic : view.value()->diagnostics)
        if (diagnostic.plugin_id == id && diagnostic.plugin_version == version)
            return Result<nlohmann::json>::Error(diagnostic.status);
    for (const auto& package : view.value()->packages) {
        if (package.manifest.plugin_id != id || package.manifest.version != version) continue;
        auto read = [&](const std::string& path) -> nlohmann::json {
            for (const auto& file : package.files)
                if (file.relative_path.generic_string() == path)
                    return io::parse_json_or_throw(file.content);
            return nlohmann::json::object();
        };
        auto metadata = read("package.json");
        auto interfaces = nlohmann::json::array();
        for (const auto& item : metadata.value("interfaces", nlohmann::json::array())) {
            const auto path = item.at("path").get<std::string>();
            auto field = item;
            field["interface_json"] = read(path);
            field["editor_payload"] =
                read("editor/payloads/" + std::filesystem::path(path).filename().generic_string());
            interfaces.push_back(std::move(field));
        }
        // Package file inventories and sample payloads are not editor inputs.
        metadata.erase("files");
        return Result<nlohmann::json>::Ok({{"ok", true},
                                           {"plugin_id", id},
                                           {"plugin_version", version},
                                           {"install_root", package.package_root.generic_string()},
                                           {"package_json", std::move(metadata)},
                                           {"manifest_json", read("manifest.json")},
                                           {"interfaces", std::move(interfaces)}});
    }
    return Result<nlohmann::json>::Error(ErrorCode::kPluginNotFound,
                                         "Plugin editor description not found");
} catch (const std::exception& error) {
    return Result<nlohmann::json>::Error(ErrorCode::kSchemaViolation, error.what());
}
}  // namespace openocean::plugin
