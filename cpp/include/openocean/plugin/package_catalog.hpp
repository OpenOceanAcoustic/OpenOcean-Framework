#pragma once
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <nlohmann/json.hpp>
#include <tuple>

#include "openocean/plugin/sdk.hpp"
namespace openocean::plugin {
struct PluginStoreEntry {
    std::string plugin_id;
    std::string plugin_version;
    std::string abi_version;
    std::string package_digest;
    std::filesystem::path install_root;
    std::uint64_t generation = 1;
    Status discovery_status = Status::Ok();
};
[[nodiscard]] Result<std::vector<PluginStoreEntry>> list_installed_plugins(
    const std::filesystem::path& root);
// One run-preparation lifetime. Every exact package is fully checked once; only
// metadata needed by resolvers is retained. Never reuse across preparations.
class PackageInspectionSession {
public:
    struct CatalogSnapshot {
        nlohmann::json identity;
        std::vector<std::reference_wrapper<const ApkgPackage>> packages;
    };
    explicit PackageInspectionSession(std::size_t max_metadata_bytes)
        : max_bytes_(max_metadata_bytes) {}
    Result<ApkgPackage> runtime_description(const PluginStoreEntry& entry);
    [[nodiscard]] CatalogSnapshot catalog_snapshot() const;

private:
    using Key =
        std::tuple<std::filesystem::path, std::string, std::string, std::string, std::uint64_t>;
    std::map<Key, ApkgPackage> packages_;
    std::size_t max_bytes_;
    std::size_t bytes_ = 0;
};
Result<ApkgPackage> inspect_for_preparation(
    const PluginStoreEntry& entry, const std::shared_ptr<PackageInspectionSession>& session);
struct PackageCatalogDiagnostic {
    std::string plugin_id;
    std::string plugin_version;
    Status status;
};
struct PackageCatalogSnapshot {
    nlohmann::json identity;
    std::vector<ApkgPackage> packages;
    std::vector<PackageCatalogDiagnostic> diagnostics;
    std::size_t resident_bytes = 0;
};
// Caller holds the installation store read gate while taking a snapshot.
// This cache is for authoring descriptions, never proof of executable integrity.
class PackageCatalog {
public:
    PackageCatalog(std::filesystem::path root, std::size_t max_bytes)
        : root_(std::move(root)), max_bytes_(max_bytes) {}
    [[nodiscard]] Result<std::shared_ptr<const PackageCatalogSnapshot>> snapshot() const;
    // Call after a successful store transaction, under the installation gate.
    void invalidate();
    [[nodiscard]] Result<nlohmann::json> editor_description(std::string_view id,
                                                            std::string_view version) const;

private:
    std::filesystem::path root_;
    std::size_t max_bytes_;
    mutable std::mutex refresh_mutex_;
    mutable std::mutex mutex_;
    mutable std::shared_ptr<const PackageCatalogSnapshot> current_;
};
}  // namespace openocean::plugin
