#include "openocean/schema/validator.hpp"

#include <nlohmann/json.hpp>
#include <unordered_set>

#include "openocean/io/json.hpp"

namespace openocean {
namespace schema {

namespace {

bool type_matches(const nlohmann::json& value, FieldType type) {
    switch (type) {
        case FieldType::kNull:
            return value.is_null();
        case FieldType::kBool:
            return value.is_boolean();
        case FieldType::kInt64:
            return value.is_number_integer();
        case FieldType::kFloat64:
            return value.is_number();
        case FieldType::kString:
            return value.is_string();
        case FieldType::kObject:
            return value.is_object();
        case FieldType::kArray:
            return value.is_array();
    }
    return false;
}

}  // namespace

bool ValidationResult::ok() const noexcept {
    for (const auto& diag : diagnostics) {
        if (diag.severity == diagnostics::Severity::kError ||
            diag.severity == diagnostics::Severity::kFatal) {
            return false;
        }
    }
    return true;
}

void ValidationResult::add_error(std::string code, std::string message, std::string field_path,
                                 std::string suggestion) {
    auto diag = diagnostics::Diagnostic::error(std::move(code), std::move(message));
    diag.field_path = std::move(field_path);
    diag.suggestion = std::move(suggestion);
    diagnostics.push_back(std::move(diag));
}

ValidationResult SchemaValidator::validate_schema(const Schema& schema) const {
    ValidationResult result;
    if (schema.name.empty()) {
        result.add_error("OO-SCHEMA-001", "schema name is required", "name",
                         "Provide a stable schema name.");
    }
    if (schema.version == 0) {
        result.add_error("OO-SCHEMA-002", "schema version must be greater than zero", "version",
                         "Start schema versions at 1.");
    }

    std::unordered_set<std::string> names;
    for (std::size_t i = 0; i < schema.fields.size(); ++i) {
        const auto& field = schema.fields[i];
        auto path = "fields[" + std::to_string(i) + "]";
        if (field.name.empty()) {
            result.add_error("OO-SCHEMA-003", "field name is required", path + ".name",
                             "Give every field a stable field path segment.");
        } else if (!names.insert(field.name).second) {
            result.add_error("OO-SCHEMA-004", "duplicate field name: " + field.name, path + ".name",
                             "Field names must be unique inside a schema.");
        }
        if (field.type == FieldType::kNull) {
            result.add_error("OO-SCHEMA-005", "field type is required", path + ".type",
                             "Use bool, int64, float64, string, object, or array.");
        }
    }
    return result;
}

ValidationResult SchemaValidator::validate_json(const Schema& schema,
                                                std::string_view json_text) const {
    auto result = validate_schema(schema);
    auto parsed = io::parse_json(json_text);
    if (!parsed.ok() || !parsed.value().is_object()) {
        result.add_error("OO-SCHEMA-JSON-001", "input is not a valid JSON object", "$",
                         "Provide an object matching the schema fields.");
        return result;
    }

    const auto& j = parsed.value();
    for (const auto& field : schema.fields) {
        auto it = j.find(field.name);
        if (it == j.end()) {
            if (field.required) {
                result.add_error("OO-SCHEMA-JSON-002", "required field is missing: " + field.name,
                                 field.name,
                                 "Add the missing field before compiling the workflow.");
            }
            continue;
        }
        if (!type_matches(*it, field.type)) {
            result.add_error("OO-SCHEMA-JSON-003", "field has wrong type: " + field.name,
                             field.name, "Expected " + std::string(to_string(field.type)) + ".");
        }
    }

    return result;
}

}  // namespace schema
}  // namespace openocean
