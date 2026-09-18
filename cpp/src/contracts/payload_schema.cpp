#include "openocean/contracts/payload_schema.hpp"

#include <nlohmann/json.hpp>
#include <set>
#include <stdexcept>

#include "openocean/contracts/domain_contract.hpp"
#include "openocean/io/json.hpp"

namespace openocean::contracts {

std::string_view to_string(PayloadValueType type) noexcept {
    switch (type) {
        case PayloadValueType::kString:
            return "string";
        case PayloadValueType::kFloat64:
            return "float64";
        case PayloadValueType::kInt64:
            return "int64";
        case PayloadValueType::kBool:
            return "bool";
        case PayloadValueType::kJson:
            return "json";
        case PayloadValueType::kArrayFloat64:
            return "array<float64>";
        case PayloadValueType::kTensorFloat64:
            return "tensor<float64>";
        case PayloadValueType::kArtifactRef:
            return "artifact_ref";
        case PayloadValueType::kUnknown:
            return "unknown";
    }
    return "unknown";
}

PayloadValueType payload_value_type_from_string(std::string_view text) noexcept {
    if (text == "string") return PayloadValueType::kString;
    if (text == "float64") return PayloadValueType::kFloat64;
    if (text == "int64") return PayloadValueType::kInt64;
    if (text == "bool") return PayloadValueType::kBool;
    if (text == "json") return PayloadValueType::kJson;
    if (text == "array<float64>") return PayloadValueType::kArrayFloat64;
    if (text == "tensor<float64>") return PayloadValueType::kTensorFloat64;
    if (text == "artifact_ref") return PayloadValueType::kArtifactRef;
    return PayloadValueType::kUnknown;
}

Result<std::optional<nlohmann::json>> FieldSchema::resolved_default() const {
    using Output = Result<std::optional<nlohmann::json>>;
    if (default_value_object && !default_value.empty())
        return Output::Error(ErrorCode::kInvalidArgument,
                             "field default has both object and legacy text");
    if (default_value_object) {
        auto status = io::validate_json(*default_value_object);
        if (!status.ok()) return Output::Error(status);
        return Output::Ok(default_value_object);
    }
    if (default_value.empty()) return Output::Ok(std::nullopt);
    auto parsed = io::parse_json(default_value);
    if (parsed.ok()) return Output::Ok(std::move(parsed).value());
    if (type == PayloadValueType::kString)
        return Output::Ok(nlohmann::json(default_value));  // Explicit legacy raw-string spelling.
    return Output::Error(parsed.status());
}

bool FieldSchema::operator==(const FieldSchema& rhs) const {
    auto left_default = resolved_default();
    auto right_default = rhs.resolved_default();
    if (!left_default.ok() || !right_default.ok()) return false;
    return id == rhs.id && type == rhs.type && required == rhs.required &&
           left_default.value() == right_default.value() && unit == rhs.unit && min == rhs.min &&
           max == rhs.max && enum_values == rhs.enum_values && shape == rhs.shape &&
           semantic_tags == rhs.semantic_tags && description == rhs.description && path == rhs.path;
}

const FieldSchema* PayloadSchema::field(std::string_view id) const noexcept {
    for (const auto& candidate : fields) {
        if (candidate.id == id) return &candidate;
    }
    return nullptr;
}

const FieldSchema* PayloadSchema::field(const core::FieldPath& path) const {
    for (const auto& candidate : fields) {
        if (candidate.path) {
            if (*candidate.path == path) return &candidate;
        } else {
            auto legacy = core::FieldPath::parse_legacy_dot(candidate.id);
            if (legacy.ok() && legacy.value() == path) return &candidate;
        }
    }
    return nullptr;
}

ContractValidationResult PayloadSchema::validate() const {
    ContractValidationResult result;
    if (schema_id.empty()) {
        result.add_error("OO-CONTRACT-SCHEMA-001", "payload schema requires schema_id", "schema_id",
                         "Assign a stable, versioned schema id before cross-node use.");
    }
    if (schema_version.empty()) {
        result.add_error("OO-CONTRACT-SCHEMA-002", "payload schema requires schema_version",
                         "schema_version",
                         "Version schema changes so cache and snapshot facts remain auditable.");
    }

    std::set<std::string> seen;
    std::set<core::FieldPath> paths;
    for (const auto& field_schema : fields) {
        auto path = field_schema.path ? Result<core::FieldPath>::Ok(*field_schema.path)
                                      : core::FieldPath::parse_legacy_dot(field_schema.id);
        if (!path.ok() || !paths.insert(path.value()).second)
            result.add_error("OO-CONTRACT-SCHEMA-PATH", "field path is invalid or duplicated",
                             "fields.path", "Declare unique explicit field paths.");
        auto default_result = field_schema.resolved_default();
        if (!default_result.ok())
            result.add_error("OO-CONTRACT-SCHEMA-DEFAULT", default_result.status().message(),
                             "fields.default", "Use one typed default value.");
        if (field_schema.id.empty()) {
            result.add_error("OO-CONTRACT-SCHEMA-003", "payload field requires id", "fields[].id",
                             "Give every field a stable id.");
        } else if (!seen.insert(field_schema.id).second) {
            result.add_error("OO-CONTRACT-SCHEMA-004", "payload schema contains duplicate field id",
                             "fields." + field_schema.id, "Rename duplicate payload fields.");
        }
        if (field_schema.type == PayloadValueType::kUnknown) {
            result.add_error("OO-CONTRACT-SCHEMA-005", "payload field has unknown type",
                             "fields." + field_schema.id + ".type",
                             "Use a supported payload field type.");
        }
        if (field_schema.min && field_schema.max && *field_schema.min > *field_schema.max) {
            result.add_error("OO-CONTRACT-SCHEMA-006", "payload field min is greater than max",
                             "fields." + field_schema.id, "Fix the field range.");
        }
    }
    if (!contract_package_closure.empty()) {
        auto registry = DomainContractRegistry::from_descriptors(contract_package_closure);
        if (!registry.ok() || !registry.value().contains(schema_id, schema_version))
            result.add_error("OO-CONTRACT-PACKAGE-001",
                             registry.ok() ? "schema is absent from the exact contract closure"
                                           : registry.status().message(),
                             "contract_package_closure",
                             "Install and bind the complete exact contract closure.");
    }
    return result;
}

std::string PayloadSchema::to_json() const { return to_json_object().dump(); }

nlohmann::json PayloadSchema::to_json_object() const {
    nlohmann::json j;
    j["schema_id"] = schema_id;
    j["schema_version"] = schema_version;
    if (!contract_package_closure.empty()) j["contract_package_closure"] = contract_package_closure;
    j["description"] = description;
    j["fields"] = nlohmann::json::array();
    for (const auto& field_schema : fields) {
        nlohmann::json f;
        f["id"] = field_schema.id;
        if (field_schema.path) f["path"] = field_schema.path->to_json();
        f["type"] = std::string(to_string(field_schema.type));
        f["required"] = field_schema.required;
        auto default_result = field_schema.resolved_default();
        if (!default_result.ok()) throw std::invalid_argument(default_result.status().message());
        if (default_result.value()) f["default_value_object"] = *default_result.value();
        f["unit"] = field_schema.unit;
        if (field_schema.min) f["min"] = *field_schema.min;
        if (field_schema.max) f["max"] = *field_schema.max;
        f["enum_values"] = field_schema.enum_values;
        f["shape"] = field_schema.shape;
        f["semantic_tags"] = field_schema.semantic_tags;
        f["description"] = field_schema.description;
        j["fields"].push_back(std::move(f));
    }
    return j;
}

Result<PayloadSchema> PayloadSchema::from_json(std::string_view json_text) noexcept {
    auto decoded = io::parse_json(json_text);
    if (!decoded.ok()) return Result<PayloadSchema>::Error(decoded.status());
    return from_json_object(decoded.value());
}
Result<PayloadSchema> PayloadSchema::from_json_object(const nlohmann::json& j) noexcept try {
    auto bounded = io::validate_json(j);
    if (!bounded.ok()) return Result<PayloadSchema>::Error(bounded);
    if (!j.is_object()) {
        return Result<PayloadSchema>::Error(ErrorCode::kParseError,
                                            "payload schema json is invalid");
    }

    if (j.contains("fields") && !j.at("fields").is_array())
        throw std::invalid_argument("fields must be an array");
    PayloadSchema schema;
    schema.schema_id = j.value("schema_id", "");
    schema.schema_version = j.value("schema_version", "");
    schema.contract_package_closure =
        j.value("contract_package_closure", std::vector<std::string>{});
    schema.description = j.value("description", "");
    const auto fields_it = j.find("fields");
    if (fields_it != j.end() && fields_it->is_array()) {
        for (const auto& item : *fields_it) {
            if (!item.is_object()) throw std::invalid_argument("array entry must be an object");
            FieldSchema field_schema;
            field_schema.id = item.value("id", "");
            if (item.contains("path")) {
                auto path = core::FieldPath::from_json(item.at("path"));
                if (!path.ok()) return Result<PayloadSchema>::Error(path.status());
                field_schema.path = std::move(path).value();
            }
            field_schema.type = payload_value_type_from_string(item.value("type", ""));
            field_schema.required = item.value("required", false);
            field_schema.default_value = item.value("default_value", "");
            if (item.contains("default_value_object"))
                field_schema.default_value_object = item.at("default_value_object");
            auto default_result = field_schema.resolved_default();
            if (!default_result.ok()) return Result<PayloadSchema>::Error(default_result.status());
            field_schema.default_value_object = std::move(default_result).value();
            field_schema.default_value.clear();
            field_schema.unit = item.value("unit", "");
            if (auto it = item.find("min"); it != item.end() && it->is_number()) {
                field_schema.min = it->get<double>();
            }
            if (auto it = item.find("max"); it != item.end() && it->is_number()) {
                field_schema.max = it->get<double>();
            }
            if (auto it = item.find("enum_values"); it != item.end() && it->is_array()) {
                field_schema.enum_values = it->get<std::vector<std::string>>();
            }
            if (auto it = item.find("shape"); it != item.end() && it->is_array()) {
                field_schema.shape = it->get<std::vector<int>>();
            }
            if (auto it = item.find("semantic_tags"); it != item.end() && it->is_array()) {
                field_schema.semantic_tags = it->get<std::vector<std::string>>();
            }
            field_schema.description = item.value("description", "");
            schema.fields.push_back(std::move(field_schema));
        }
    }
    return Result<PayloadSchema>::Ok(std::move(schema));
} catch (const std::exception& error) {
    return Result<PayloadSchema>::Error(ErrorCode::kParseError, error.what());
} catch (...) {
    return Result<PayloadSchema>::Error(ErrorCode::kParseError, "invalid PayloadSchema JSON");
}

bool PayloadSchema::operator==(const PayloadSchema& rhs) const {
    return schema_id == rhs.schema_id && schema_version == rhs.schema_version &&
           contract_package_closure == rhs.contract_package_closure &&
           description == rhs.description && fields == rhs.fields;
}

}  // namespace openocean::contracts
