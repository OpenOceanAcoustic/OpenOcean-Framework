#include "openocean/plugin/contract_package.hpp"

#include <fstream>
#include <map>
#include <nlohmann/json.hpp>
#include <set>

#include "openocean/hashing/sha256.hpp"
#include "sdk_files.hpp"
#include "sdk_store_write_lock.hpp"
namespace openocean::plugin {
namespace {
using Json = nlohmann::json;
Status failure(std::string text) {
    return Status::Error(ErrorCode::kSchemaViolation, std::move(text), "plugin.contract_package",
                         {}, {}, "contract_packages",
                         "Use immutable descriptors with an exact verified closure.");
}
Result<std::map<std::string, std::string>> read_catalog(const std::filesystem::path& file) try {
    std::error_code ec;
    if (!std::filesystem::exists(file, ec) && !ec)
        return Result<std::map<std::string, std::string>>::Ok({});
    const auto bytes = std::filesystem::file_size(file, ec);
    if (ec || bytes > 64U * 1024U * 1024U)
        return Result<std::map<std::string, std::string>>::Error(
            failure("unreadable or oversized contract catalog"));
    std::ifstream stream(file, std::ios::binary);
    if (!stream)
        return Result<std::map<std::string, std::string>>::Error(
            failure("cannot open contract catalog"));
    std::string text(static_cast<std::size_t>(bytes), '\0');
    stream.read(text.data(), static_cast<std::streamsize>(bytes));
    if (!stream)
        return Result<std::map<std::string, std::string>>::Error(
            failure("incomplete contract catalog read"));
    auto json = Json::parse(text);
    if (json.at("format") != "openocean.contract-catalog.v1")
        return Result<std::map<std::string, std::string>>::Error(
            failure("unsupported contract catalog"));
    auto entries = json.at("descriptors").get<std::map<std::string, std::string>>();
    for (const auto& [key, raw] : entries) {
        auto descriptor = Json::parse(raw);
        const auto expected = descriptor.at("package").at("id").get<std::string>() + "@" +
                              descriptor.at("package").at("version").get<std::string>();
        if (expected != key)
            return Result<std::map<std::string, std::string>>::Error(
                failure("contract catalog identity mismatch"));
    }
    return Result<std::map<std::string, std::string>>::Ok(std::move(entries));
} catch (const std::exception& e) {
    return Result<std::map<std::string, std::string>>::Error(failure(e.what()));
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
    std::map<std::string, std::string> contract_identities;
    for (const auto& [key, raw] : catalog.value()) {
        (void)key;
        const auto parsed = Json::parse(raw);
        for (const auto& contract : parsed.at("contracts")) {
            const auto identity =
                contract.at("id").get<std::string>() + "@" +
                (contract.at("version").is_string() ? contract.at("version").get<std::string>()
                                                    : contract.at("version").dump());
            const auto encoded = contract.dump();
            auto [entry, inserted] = contract_identities.emplace(identity, encoded);
            if (!inserted && entry->second != encoded)
                return Result<std::vector<contracts::ContractPackageLock>>::Error(
                    failure("corrupt conflicting installed contract identity"));
        }
    }
    for (const auto& raw : descriptors) {
        const auto json = Json::parse(raw);
        const auto key = json.at("package").at("id").get<std::string>() + "@" +
                         json.at("package").at("version").get<std::string>();
        auto [it, inserted] = catalog.value().emplace(key, raw);
        if (!inserted && it->second != raw)
            return Result<std::vector<contracts::ContractPackageLock>>::Error(
                failure("immutable package identity conflict: " + key));
        for (const auto& contract : json.at("contracts")) {
            const auto identity =
                contract.at("id").get<std::string>() + "@" +
                (contract.at("version").is_string() ? contract.at("version").get<std::string>()
                                                    : contract.at("version").dump());
            auto [entry, added] = contract_identities.emplace(identity, contract.dump());
            if (!added && entry->second != contract.dump())
                return Result<std::vector<contracts::ContractPackageLock>>::Error(
                    failure("immutable contract identity conflict: " + identity));
        }
    }
    const auto serialized =
        Json{{"format", "openocean.contract-catalog.v1"}, {"descriptors", catalog.value()}}.dump();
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
    std::set<std::string> seen;
    for (const auto& item : lock) {
        const auto key = item.package_id + "@" + item.version;
        auto it = catalog.value().find(key);
        if (!seen.insert(key).second || it == catalog.value().end() ||
            hashing::sha256(it->second) != item.digest)
            return Result<std::vector<std::string>>::Error(
                failure("missing or changed locked contract package: " + key));
        descriptors.push_back(it->second);
    }
    auto registry = contracts::DomainContractRegistry::from_descriptors(descriptors);
    if (!registry.ok()) return Result<std::vector<std::string>>::Error(registry.status());
    return Result<std::vector<std::string>>::Ok(std::move(descriptors));
}
}  // namespace openocean::plugin
