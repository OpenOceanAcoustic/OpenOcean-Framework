#include "openocean/contracts/domain_contract.hpp"

#include <algorithm>
#include <cmath>
#include <functional>
#include <limits>
#include <set>
#include <stdexcept>

#include "openocean/contracts/artifact_ref.hpp"
#include "openocean/hashing/sha256.hpp"
namespace openocean::contracts {
namespace {
using Json = nlohmann::json;
Status error(std::string message, std::string path) {
    return Status::Error(ErrorCode::kSchemaViolation, std::move(message), "contracts.domain", {},
                         {}, std::move(path),
                         "Use the exact registered contract and repair the reported value.");
}
std::string version(const Json& value) {
    if (value.is_string() && !value.get_ref<const std::string&>().empty())
        return value.get<std::string>();
    if (value.is_number_integer() && value.get<std::int64_t>() > 0) return value.dump();
    throw std::invalid_argument("contract version must be a nonempty string or positive integer");
}
bool primitive(std::string_view type) {
    return type == "string" || type == "bool" || type == "int64" || type == "float64" ||
           type == "artifact";
}
void require(bool condition, std::string message) {
    if (!condition) throw std::invalid_argument(std::move(message));
}
std::string nonempty(const Json& value, const char* key) {
    auto text = value.at(key).get<std::string>();
    require(!text.empty() && text.size() <= 256 && text.find('\0') == std::string::npos &&
                text.find('@') == std::string::npos,
            std::string("invalid identity: ") + key);
    return text;
}
}  // namespace
Result<Json> parse_contract_json(std::string_view bytes) try {
    if (bytes.size() > 16U * 1024U * 1024U)
        return Result<Json>::Error(error("contract JSON exceeds 16 MiB", "payload"));
    std::vector<std::set<std::string>> keys;
    auto parsed = Json::parse(bytes, [&](int depth, Json::parse_event_t event, Json& value) {
        require(depth <= 64, "contract JSON nesting exceeds 64");
        if (event == Json::parse_event_t::object_start) keys.emplace_back();
        if (event == Json::parse_event_t::key)
            require(!keys.empty() && keys.back().insert(value.get<std::string>()).second,
                    "duplicate contract JSON member");
        if (event == Json::parse_event_t::object_end) keys.pop_back();
        return true;
    });
    return Result<Json>::Ok(std::move(parsed));
} catch (const std::exception& e) {
    return Result<Json>::Error(error(e.what(), "payload"));
}

Result<DomainContractRegistry> DomainContractRegistry::from_descriptors(
    const std::vector<std::string>& descriptors) try {
    require(!descriptors.empty() && descriptors.size() <= 256,
            "contract closure size must be 1..256");
    DomainContractRegistry out;
    std::map<std::string, Json> packages;
    std::map<std::string, std::string> digests;
    std::map<std::string, std::string> owners;
    std::size_t bytes = 0;
    for (const auto& raw : descriptors) {
        bytes += raw.size();
        require(bytes <= 16U * 1024U * 1024U, "contract closure exceeds 16 MiB");
        auto parsed = parse_contract_json(raw);
        if (!parsed.ok()) return Result<DomainContractRegistry>::Error(parsed.status());
        auto json = std::move(parsed).value();
        require(json.at("format") == "openocean.contract-package.v1",
                "unsupported contract package format");
        const auto id = nonempty(json.at("package"), "id");
        const auto ver = nonempty(json.at("package"), "version");
        const auto key = id + "@" + ver;
        const auto digest = hashing::sha256(raw);
        require(!packages.contains(key), "duplicate package identity: " + key);
        require(json.at("contracts").is_array() && !json.at("contracts").empty(),
                "contracts must be nonempty array");
        require(json.at("dependencies").is_array(), "dependencies must be an array");
        out.lock_.push_back({id, ver, digest});
        digests[key] = digest;
        for (const auto& contract : json.at("contracts")) {
            const auto cid = nonempty(contract, "id");
            (void)version(contract.at("version"));
            (void)nonempty(contract, "name");
            (void)nonempty(contract, "namespace");
            require(!out.contracts_.contains(cid), "ambiguous contract id within closure: " + cid);
            require(contract.at("fields").is_array(), "contract fields must be an array");
            std::set<std::string> fields;
            for (const auto& field : contract.at("fields")) {
                const auto fid = nonempty(field, "id");
                require(fields.insert(fid).second, "duplicate contract field: " + cid + "." + fid);
                const auto type = nonempty(field, "type");
                require(primitive(type) || type == "array" || type == "ref",
                        "unknown field type: " + type);
                if (field.contains("required"))
                    require(field["required"].is_boolean(), "required must be boolean");
                if (field.contains("min")) require(field["min"].is_number(), "min must be numeric");
                if (field.contains("max")) require(field["max"].is_number(), "max must be numeric");
                if (field.contains("min") && field.contains("max"))
                    require(field["min"].get<double>() <= field["max"].get<double>(),
                            "reversed numeric bounds");
                if (type == "ref") (void)nonempty(field, "ref");
                if (type == "array") (void)nonempty(field, "items");
                if (field.contains("enum")) require(field["enum"].is_array(), "enum must be array");
                for (auto limit : {"min_items", "max_items"})
                    if (field.contains(limit))
                        require(field[limit].is_number_unsigned() ||
                                    (field[limit].is_number_integer() &&
                                     field[limit].get<std::int64_t>() >= 0),
                                "invalid array limit");
                if (field.contains("shape")) {
                    require(field["shape"].is_array(), "shape must be an array");
                    for (const auto& dim : field["shape"])
                        require(dim.is_number_integer() && dim.get<std::int64_t>() >= -1,
                                "invalid shape dimension");
                }
            }
            if (contract.contains("validators")) {
                require(contract["validators"].is_array(), "validators must be an array");
                for (const auto& validator : contract["validators"])
                    require(
                        validator.is_string() && !validator.get_ref<const std::string&>().empty(),
                        "validator must be a name");
            }
            out.contracts_[cid] = contract;
            owners[cid] = key;
        }
        packages[key] = std::move(json);
    }
    std::sort(out.lock_.begin(), out.lock_.end(), [](const auto& a, const auto& b) {
        return std::tie(a.package_id, a.version) < std::tie(b.package_id, b.version);
    });
    std::map<std::string, std::set<std::string>> reachable;
    std::set<std::string> active;
    std::map<std::string, std::size_t> package_height;
    std::function<void(const std::string&, std::size_t)> visit = [&](const std::string& key,
                                                                     std::size_t depth) {
        require(depth <= 16, "contract dependency depth exceeds 16 at " + key);
        require(!active.contains(key), "recursive contract package dependency at " + key);
        if (reachable.contains(key)) {
            require(depth + package_height.at(key) - 1 <= 16,
                    "contract dependency depth exceeds 16 through reused package " + key);
            return;
        }
        std::size_t height = 1;
        active.insert(key);
        std::set<std::string> closure{key}, seen;
        for (const auto& dep : packages.at(key).at("dependencies")) {
            const auto target = nonempty(dep, "package_id") + "@" + nonempty(dep, "version");
            require(seen.insert(target).second, "duplicate package dependency: " + target);
            require(packages.contains(target),
                    "missing exact contract dependency: " + key + " -> " + target);
            require(nonempty(dep, "digest") == digests.at(target),
                    "contract dependency digest mismatch: " + target);
            visit(target, depth + 1);
            height = std::max(height, package_height.at(target) + 1);
            closure.insert(reachable.at(target).begin(), reachable.at(target).end());
        }
        active.erase(key);
        reachable[key] = std::move(closure);
        package_height[key] = height;
    };
    for (const auto& [key, json] : packages) {
        (void)json;
        visit(key, 1);
    }
    std::map<std::string, int> marks;
    std::map<std::string, std::size_t> type_height;
    std::function<void(const std::string&, std::size_t)> check_ref = [&](const std::string& cid,
                                                                         std::size_t depth) {
        require(depth <= 64, "contract type nesting exceeds 64 at " + cid);
        require(marks[cid] != 1, "recursive contract type at " + cid);
        if (marks[cid] == 2) {
            require(depth + type_height.at(cid) - 1 <= 64,
                    "contract type nesting exceeds 64 through reused type " + cid);
            return;
        }
        std::size_t height = 1;
        marks[cid] = 1;
        for (const auto& field : out.contracts_.at(cid).at("fields")) {
            const auto type = field.at("type").get<std::string>();
            const auto ref = type == "ref"     ? field.at("ref").get<std::string>()
                             : type == "array" ? field.at("items").get<std::string>()
                                               : std::string{};
            if (ref.empty() || primitive(ref)) continue;
            require(out.contracts_.contains(ref),
                    "unresolved contract reference: " + cid + " -> " + ref);
            require(reachable.at(owners.at(cid)).contains(owners.at(ref)),
                    "reference outside declared dependency closure: " + ref);
            check_ref(ref, depth + 1);
            height = std::max(height, type_height.at(ref) + 1);
        }
        marks[cid] = 2;
        type_height[cid] = height;
    };
    for (const auto& [cid, contract] : out.contracts_) {
        (void)contract;
        check_ref(cid, 1);
    }
    return Result<DomainContractRegistry>::Ok(std::move(out));
} catch (const std::exception& e) {
    return Result<DomainContractRegistry>::Error(error(e.what(), "contract_package"));
}

bool DomainContractRegistry::contains(std::string_view id, std::string_view ver) const {
    auto it = contracts_.find(std::string(id));
    return it != contracts_.end() && version(it->second.at("version")) == ver;
}
Status DomainContractRegistry::validate_value(std::string_view id, std::string_view ver,
                                              const Json& value) const try {
    if (!contains(id, ver))
        return error("contract version is not in the locked closure", std::string(id));
    std::size_t remaining = 1024U * 1024U;
    std::function<Status(const Json&, const Json&, const std::string&, std::size_t)> field_value;
    std::function<Status(const std::string&, const Json&, const std::string&, std::size_t)> object;
    object = [&](const std::string& cid, const Json& v, const std::string& path,
                 std::size_t depth) -> Status {
        if (depth > 64 || remaining-- == 0)
            return error("contract validation budget exceeded", path);
        if (!v.is_object()) return error("expected contract object", path);
        std::set<std::string> allowed;
        for (const auto& field : contracts_.at(cid).at("fields")) {
            const auto fid = field.at("id").get<std::string>();
            allowed.insert(fid);
            const auto it = v.find(fid);
            if (it == v.end()) {
                if (field.contains("default")) {
                    const auto& fallback = field.at("default");
                    if (fallback.is_null() && !field.value("required", true)) continue;
                    auto status =
                        field_value(field, fallback, path + "." + fid + ".default", depth + 1);
                    if (!status.ok()) return status;
                } else if (field.value("required", true)) {
                    return error("required contract field missing", path + "." + fid);
                }
                continue;
            }
            if (it->is_null()) {
                if (field.value("required", true))
                    return error("required contract field is explicitly null", path + "." + fid);
                continue;
            }
            auto status = field_value(field, *it, path + "." + fid, depth + 1);
            if (!status.ok()) return status;
        }
        for (auto it = v.begin(); it != v.end(); ++it)
            if (!allowed.contains(it.key()))
                return error("undeclared contract field", path + "." + it.key());
        return Status::Ok();
    };
    field_value = [&](const Json& field, const Json& v, const std::string& path,
                      std::size_t depth) -> Status {
        if (depth > 64 || remaining-- == 0)
            return error("contract validation budget exceeded", path);
        const auto type = field.at("type").get<std::string>();
        if (type == "ref") return object(field.at("ref").get<std::string>(), v, path, depth + 1);
        if (type == "array") {
            if (!v.is_array()) return error("expected array", path);
            if (v.size() < field.value("min_items", std::size_t{0}) ||
                v.size() > field.value("max_items", std::numeric_limits<std::size_t>::max()))
                return error("array size outside contract bounds", path);
            const auto item = field.at("items").get<std::string>();
            Json item_field{{"type", primitive(item) ? item : "ref"}};
            if (!primitive(item)) item_field["ref"] = item;
            for (std::size_t i = 0; i < v.size(); ++i) {
                auto status =
                    field_value(item_field, v[i], path + "[" + std::to_string(i) + "]", depth + 1);
                if (!status.ok()) return status;
            }
            if (field.contains("shape") && !field["shape"].empty()) {
                const auto size = field["shape"][0].get<std::int64_t>();
                if (size >= 0 && static_cast<std::size_t>(size) != v.size())
                    return error("array shape mismatch", path);
                if (field["shape"].size() > 1)
                    return error(
                        "multidimensional arrays require explicit nested contracts or Artifact",
                        path);
            }
        } else if (type == "string") {
            if (!v.is_string()) return error("expected string", path);
        } else if (type == "bool") {
            if (!v.is_boolean()) return error("expected boolean", path);
        } else if (type == "int64") {
            if (!v.is_number_integer() ||
                (v.is_number_unsigned() &&
                 v.get<std::uint64_t>() >
                     static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max())))
                return error("expected signed int64", path);
        } else if (type == "float64") {
            if (!v.is_number() || !std::isfinite(v.get<double>()))
                return error("expected finite number", path);
        } else if (type == "artifact") {
            if (!v.is_object()) return error("expected ArtifactDescriptor", path);
            if (!v.contains("artifact") || !v.contains("transport"))
                return error("incomplete ArtifactDescriptor", path);
            if (v.value("kind", std::string{}) != kArtifactDescriptorKind ||
                !v.contains("descriptor_version") ||
                !v.at("descriptor_version").is_number_integer() ||
                v.at("descriptor_version") != kArtifactDescriptorVersion)
                return error("unsupported ArtifactDescriptor identity or version", path);
            const auto& transport = v.at("transport");
            if (!transport.is_object())
                return error("invalid artifact transport", path + ".transport");
            const auto kind = transport.value("kind", std::string{});
            if (kind != kArtifactTransportFile && kind != kArtifactTransportMemoryMap &&
                kind != kArtifactTransportSharedMemory && kind != kArtifactTransportExternalUri)
                return error("unknown artifact transport kind", path + ".transport.kind");
            auto ref = ArtifactRef::from_json(v.at("artifact").dump());
            if (!ref.ok() || !ref.value().validate().ok())
                return error("invalid ArtifactRef", path + ".artifact");
        }
        if (v.is_number()) {
            const auto number = v.get<double>();
            if ((field.contains("min") && number < field["min"].get<double>()) ||
                (field.contains("max") && number > field["max"].get<double>()))
                return error("numeric contract bounds violated", path);
        }
        if (field.contains("enum") &&
            std::find(field["enum"].begin(), field["enum"].end(), v) == field["enum"].end())
            return error("value outside contract enumeration", path);
        return Status::Ok();
    };
    return object(std::string(id), value, std::string(id), 0);
} catch (const std::exception& e) {
    return error(e.what(), std::string(id));
}
}  // namespace openocean::contracts
