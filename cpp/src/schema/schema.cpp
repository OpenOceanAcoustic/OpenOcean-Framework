#include "openocean/schema/schema.hpp"

#include <algorithm>
#include <nlohmann/json.hpp>

#include "openocean/io/json.hpp"

namespace openocean {
namespace schema {

std::string_view to_string(FieldType type) noexcept {
    switch (type) {
        case FieldType::kNull:
            return "null";
        case FieldType::kBool:
            return "bool";
        case FieldType::kInt64:
            return "int64";
        case FieldType::kFloat64:
            return "float64";
        case FieldType::kString:
            return "string";
        case FieldType::kObject:
            return "object";
        case FieldType::kArray:
            return "array";
    }
    return "null";
}

FieldType field_type_from_string(std::string_view text) noexcept {
    if (text == "bool") return FieldType::kBool;
    if (text == "int64" || text == "integer") return FieldType::kInt64;
    if (text == "float64" || text == "number") return FieldType::kFloat64;
    if (text == "string") return FieldType::kString;
    if (text == "object") return FieldType::kObject;
    if (text == "array") return FieldType::kArray;
    return FieldType::kNull;
}

bool Field::operator==(const Field& rhs) const noexcept {
    return name == rhs.name && type == rhs.type && required == rhs.required && unit == rhs.unit &&
           description == rhs.description && default_value == rhs.default_value;
}

void to_json(nlohmann::json& j, const Field& field) {
    j = nlohmann::json{
        {"name", field.name},
        {"type", std::string(to_string(field.type))},
        {"required", field.required},
    };
    if (!field.unit.empty()) j["unit"] = field.unit;
    if (!field.description.empty()) j["description"] = field.description;
    if (field.has_default()) {
        j["default"] = field.default_value.to_json_object();
    }
}

void from_json(const nlohmann::json& j, Field& field) {
    if (!j.is_object()) return;
    field.name = j.value("name", "");
    field.type = field_type_from_string(j.value("type", "null"));
    field.required = j.value("required", false);
    field.unit = j.value("unit", "");
    field.description = j.value("description", "");
    if (auto default_it = j.find("default"); default_it != j.end()) {
        auto decoded = core::Value::from_json_object(*default_it);
        if (!decoded.ok()) throw std::invalid_argument(decoded.status().message());
        field.default_value = std::move(decoded).value();
    }
}

const Field* Schema::find_field(std::string_view field_name) const noexcept {
    auto it = std::find_if(fields.begin(), fields.end(),
                           [&](const Field& field) { return field.name == field_name; });
    return it == fields.end() ? nullptr : &(*it);
}

bool Schema::operator==(const Schema& rhs) const noexcept {
    return name == rhs.name && version == rhs.version && description == rhs.description &&
           fields == rhs.fields;
}

void to_json(nlohmann::json& j, const Schema& schema) {
    j = nlohmann::json{
        {"name", schema.name},
        {"version", schema.version},
        {"description", schema.description},
        {"fields", schema.fields},
    };
}

void from_json(const nlohmann::json& j, Schema& schema) {
    if (!j.is_object()) return;
    schema.name = j.value("name", "");
    schema.version = j.value("version", 1U);
    schema.description = j.value("description", "");
    schema.fields.clear();

    auto fields_it = j.find("fields");
    if (fields_it == j.end() || !fields_it->is_array()) return;

    for (const auto& item : *fields_it) {
        Field field;
        from_json(item, field);
        schema.fields.push_back(std::move(field));
    }
}

std::string Schema::to_json() const {
    nlohmann::json j = *this;
    return j.dump();
}

Schema Schema::from_json(std::string_view json_text) {
    Schema schema;
    auto j = io::parse_json_or_throw(json_text);
    if (!j.is_object()) throw std::invalid_argument("schema must be a JSON object");
    openocean::schema::from_json(j, schema);
    return schema;
}

}  // namespace schema
}  // namespace openocean
