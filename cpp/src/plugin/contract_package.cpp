#include "openocean/plugin/contract_package.hpp"

#include <algorithm>
#include <fstream>
#include <map>
#include <nlohmann/json.hpp>
#include <optional>
#include <set>
#include <stdexcept>

#include "contract_version.hpp"
#include "openocean/contracts/identifiers.hpp"
#include "openocean/hashing/sha256.hpp"
#include "openocean/io/json.hpp"
#include "sdk_files.hpp"
#include "sdk_store_write_lock.hpp"
namespace openocean::plugin {
namespace {
using Json = nlohmann::json;
using PackageKey = contracts::PackageVersionKey;
using Catalog = std::map<PackageKey, std::string>;
PackageKey package_key(std::string id, std::string version) {
    return {contracts::PackageId(std::move(id)), contracts::PluginVersion(std::move(version))};
}
using ContractKey = std::pair<contracts::SchemaId, contracts::PluginVersion>;
ContractKey contract_key(const Json& contract) {
    return {contracts::SchemaId(contract.at("id").get<std::string>()),
            contracts::PluginVersion(contract.at("version").is_string()
                                         ? contract.at("version").get<std::string>()
                                         : contract.at("version").dump())};
}
Status failure(std::string text) {
    return Status::Error(ErrorCode::kSchemaViolation, std::move(text), "plugin.contract_package",
                         {}, {}, "contract_packages",
                         "Use immutable descriptors with an exact verified closure.");
}
Result<Catalog> read_catalog(const std::filesystem::path& file) try {
    std::error_code ec;
    if (!std::filesystem::exists(file, ec) && !ec) return Result<Catalog>::Ok({});
    // Size and content come from the same open handle across atomic catalog replacement.
    std::ifstream stream(file, std::ios::binary | std::ios::ate);
    if (!stream) return Result<Catalog>::Error(failure("cannot open contract catalog"));
    const auto end = stream.tellg();
    if (end < 0 || end > 64U * 1024U * 1024U)
        return Result<Catalog>::Error(failure("unreadable or oversized contract catalog"));
    const auto bytes = static_cast<std::size_t>(end);
    stream.seekg(0);
    std::string text(bytes, '\0');
    stream.read(text.data(), static_cast<std::streamsize>(bytes));
    if (!stream) return Result<Catalog>::Error(failure("incomplete contract catalog read"));
    io::JsonParseOptions parse_options;
    parse_options.max_bytes = 64U * 1024U * 1024U;
    parse_options.max_depth = 8;
    const auto json = io::parse_json_or_throw(text, parse_options);
    if (json.at("format") != "openocean.contract-catalog.v1")
        return Result<Catalog>::Error(failure("unsupported contract catalog"));
    const auto wire_entries = json.at("descriptors").get<std::map<std::string, std::string>>();
    Catalog entries;
    for (const auto& [encoded_key, raw] : wire_entries) {
        auto key = PackageKey::parse_legacy(encoded_key);
        if (!key.ok()) return Result<Catalog>::Error(key.status());
        auto parsed = contracts::parse_contract_json(raw);
        if (!parsed.ok()) return Result<Catalog>::Error(parsed.status());
        const auto& descriptor = parsed.value();
        auto expected = package_key(descriptor.at("package").at("id").get<std::string>(),
                                    descriptor.at("package").at("version").get<std::string>());
        if (expected != key.value())
            return Result<Catalog>::Error(failure("contract catalog identity mismatch"));
        entries.emplace(std::move(key).value(), raw);
    }
    return Result<Catalog>::Ok(std::move(entries));
} catch (const std::exception& e) {
    return Result<Catalog>::Error(failure(e.what()));
}
}  // namespace
Result<std::vector<contracts::ContractPackageLock>> install_contract_packages(
    const std::filesystem::path& root, const std::vector<std::string>& descriptors) try {
    if (root.empty())
        return Result<std::vector<contracts::ContractPackageLock>>::Error(
            failure("contract store root is required"));
    auto registry = contracts::DomainContractRegistry::from_descriptors(descriptors);
    if (!registry.ok())
        return Result<std::vector<contracts::ContractPackageLock>>::Error(registry.status());
    auto guard = sdk_detail::PluginStoreWriteGuard::acquire(root / "contracts");
    if (!guard.ok())
        return Result<std::vector<contracts::ContractPackageLock>>::Error(guard.status());
    const auto file = root / "contracts" / "catalog.json";
    auto catalog = read_catalog(file);
    if (!catalog.ok())
        return Result<std::vector<contracts::ContractPackageLock>>::Error(catalog.status());
    std::map<ContractKey, std::string> contract_identities;
    for (const auto& [key, raw] : catalog.value()) {
        (void)key;
        const auto parsed = io::parse_json_or_throw(raw);
        for (const auto& contract : parsed.at("contracts")) {
            const auto identity = contract_key(contract);
            const auto encoded = contract.dump();
            auto [entry, inserted] = contract_identities.emplace(identity, encoded);
            if (!inserted && entry->second != encoded)
                return Result<std::vector<contracts::ContractPackageLock>>::Error(
                    failure("corrupt conflicting installed contract identity"));
        }
    }
    for (const auto& raw : descriptors) {
        const auto json = io::parse_json_or_throw(raw);
        const auto key = package_key(json.at("package").at("id").get<std::string>(),
                                     json.at("package").at("version").get<std::string>());
        auto [it, inserted] = catalog.value().emplace(key, raw);
        if (!inserted && it->second != raw)
            return Result<std::vector<contracts::ContractPackageLock>>::Error(
                failure("immutable package identity conflict: " + key.diagnostic()));
        for (const auto& contract : json.at("contracts")) {
            const auto identity = contract_key(contract);
            auto [entry, added] = contract_identities.emplace(identity, contract.dump());
            if (!added && entry->second != contract.dump())
                return Result<std::vector<contracts::ContractPackageLock>>::Error(
                    failure("immutable contract identity conflict: " + identity.first.value()));
        }
    }
    std::map<std::string, std::string> wire_catalog;
    for (const auto& [key, raw] : catalog.value()) {
        auto legacy = key.legacy_text();
        if (!legacy.ok())
            return Result<std::vector<contracts::ContractPackageLock>>::Error(legacy.status());
        wire_catalog.emplace(std::move(legacy).value(), raw);
    }
    const auto serialized =
        Json{{"format", "openocean.contract-catalog.v1"}, {"descriptors", wire_catalog}}.dump();
    if (serialized.size() > 64U * 1024U * 1024U)
        return Result<std::vector<contracts::ContractPackageLock>>::Error(
            failure("contract catalog budget exceeded"));
    auto written = sdk_detail::write_text_file(file, serialized);
    if (!written.ok()) return Result<std::vector<contracts::ContractPackageLock>>::Error(written);
    return Result<std::vector<contracts::ContractPackageLock>>::Ok(registry.value().lock());
} catch (const std::exception& e) {
    return Result<std::vector<contracts::ContractPackageLock>>::Error(failure(e.what()));
}
Result<std::vector<std::string>> load_contract_packages(
    const std::filesystem::path& root, const std::vector<contracts::ContractPackageLock>& lock) {
    if (root.empty())
        return Result<std::vector<std::string>>::Error(failure("contract store root is required"));
    auto catalog = read_catalog(root / "contracts" / "catalog.json");
    if (!catalog.ok()) return Result<std::vector<std::string>>::Error(catalog.status());
    std::vector<std::string> descriptors;
    std::set<PackageKey> seen;
    for (const auto& item : lock) {
        const auto key = package_key(item.package_id, item.version);
        auto it = catalog.value().find(key);
        if (!seen.insert(key).second || it == catalog.value().end() ||
            hashing::sha256(it->second) != item.digest)
            return Result<std::vector<std::string>>::Error(
                failure("missing or changed locked contract package: " + key.diagnostic()));
        descriptors.push_back(it->second);
    }
    auto registry = contracts::DomainContractRegistry::from_descriptors(descriptors);
    if (!registry.ok()) return Result<std::vector<std::string>>::Error(registry.status());
    return Result<std::vector<std::string>>::Ok(std::move(descriptors));
}
Result<ResolvedContractPackages> resolve_contract_packages(
    const std::filesystem::path& root,
    const std::vector<ContractPackageRequirement>& requirements) try {
    if (root.empty() || requirements.empty() || requirements.size() > 256)
        return Result<ResolvedContractPackages>::Error(
            failure("resolution requires a store and 1..256 requirements"));
    std::map<std::string, std::vector<sdk_detail::ContractVersionConstraint>> constraints;
    for (const auto& requirement : requirements) {
        if (requirement.package_id.empty() || requirement.package_id.size() > 256 ||
            requirement.package_id.find('@') != std::string::npos ||
            requirement.package_id.find('\0') != std::string::npos)
            return Result<ResolvedContractPackages>::Error(
                failure("invalid required package identity"));
        auto constraint =
            sdk_detail::parse_contract_version_constraint(requirement.version_constraint);
        if (!constraint.ok()) return Result<ResolvedContractPackages>::Error(constraint.status());
        constraints[requirement.package_id].push_back(std::move(constraint).value());
    }
    // Read once: concurrent publication cannot change candidates during resolution.
    auto catalog = read_catalog(root / "contracts" / "catalog.json");
    if (!catalog.ok()) return Result<ResolvedContractPackages>::Error(catalog.status());
    std::vector<PackageKey> pending;
    for (const auto& [package_id, requested] : constraints) {
        std::optional<sdk_detail::ContractSemVer> best;
        bool ambiguous = false;
        for (const auto& [key, raw] : catalog.value()) {
            (void)raw;
            if (key.package_id.value() != package_id) continue;
            auto candidate = sdk_detail::parse_contract_semver(key.version.value());
            // Legacy non-SemVer identities remain available through exact lock loading.
            if (!candidate.ok()) continue;
            if (!std::all_of(requested.begin(), requested.end(), [&](const auto& requirement) {
                    return requirement.matches(candidate.value());
                }))
                continue;
            const auto comparison =
                best ? sdk_detail::compare_contract_semver(candidate.value(), *best) : 1;
            if (comparison > 0) {
                best = std::move(candidate).value();
                ambiguous = false;
            } else if (comparison == 0 && best->identity != candidate.value().identity)
                ambiguous = true;
        }
        if (!best || ambiguous)
            return Result<ResolvedContractPackages>::Error(failure(
                !best
                    ? "no installed version satisfies requirements for " + package_id
                    : "equal SemVer precedence is ambiguous; request an exact build identity for " +
                          package_id));
        pending.push_back(package_key(package_id, best->identity));
    }
    Catalog selected;
    std::map<std::string, std::string> selected_versions;
    while (!pending.empty()) {
        const auto key = std::move(pending.back());
        pending.pop_back();
        if (selected.contains(key)) continue;
        if (selected.size() >= 256)
            return Result<ResolvedContractPackages>::Error(
                failure("resolved contract closure exceeds 256 packages"));
        const auto found = catalog.value().find(key);
        if (found == catalog.value().end())
            return Result<ResolvedContractPackages>::Error(
                failure("missing exact dependency " + key.diagnostic()));
        auto parsed = contracts::parse_contract_json(found->second);
        if (!parsed.ok()) return Result<ResolvedContractPackages>::Error(parsed.status());
        const auto& json = parsed.value();
        const auto id = json.at("package").at("id").get<std::string>();
        const auto version = json.at("package").at("version").get<std::string>();
        auto [chosen, inserted] = selected_versions.emplace(id, version);
        if (!inserted && chosen->second != version)
            return Result<ResolvedContractPackages>::Error(failure(
                "selected root conflicts with an exact dependency version: " + key.diagnostic()));
        selected.emplace(key, found->second);
        for (const auto& dependency : json.at("dependencies")) {
            const auto target = package_key(dependency.at("package_id").get<std::string>(),
                                            dependency.at("version").get<std::string>());
            const auto entry = catalog.value().find(target);
            if (entry == catalog.value().end() ||
                hashing::sha256(entry->second) != dependency.at("digest").get<std::string>())
                return Result<ResolvedContractPackages>::Error(
                    failure("missing or changed exact dependency: " + key.diagnostic() + " -> " +
                            target.diagnostic()));
            if (pending.size() >= 65536)
                return Result<ResolvedContractPackages>::Error(
                    failure("contract dependency edge budget exceeded"));
            pending.push_back(target);
        }
    }
    ResolvedContractPackages result;
    for (const auto& [key, raw] : selected) {
        (void)key;
        result.descriptors.push_back(raw);
    }
    auto registry = contracts::DomainContractRegistry::from_descriptors(result.descriptors);
    if (!registry.ok()) return Result<ResolvedContractPackages>::Error(registry.status());
    result.lock = registry.value().lock();
    return Result<ResolvedContractPackages>::Ok(std::move(result));
} catch (const std::exception& e) {
    return Result<ResolvedContractPackages>::Error(failure(e.what()));
}
}  // namespace openocean::plugin
