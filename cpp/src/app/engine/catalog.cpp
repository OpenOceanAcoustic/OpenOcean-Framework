#include "catalog.hpp"

#include <filesystem>
#include <nlohmann/json.hpp>
#include <string>
#include <utility>

#include "diagnostics.hpp"
#include "openocean/contracts/payload_schema.hpp"
#include "openocean/io/json.hpp"
#include "openocean/plugin/sdk.hpp"

namespace openocean::app::engine {
namespace fs = std::filesystem;
using Json = nlohmann::ordered_json;
[[nodiscard]] contracts::PayloadSchema builtin_payload_schema(std::string schema_id,
                                                              std::string field_id) {
    contracts::PayloadSchema schema;
    schema.schema_id = std::move(schema_id);
    schema.schema_version = "1.0.0";
    contracts::FieldSchema field;
    field.id = std::move(field_id);
    field.type = contracts::PayloadValueType::kJson;
    field.required = false;
    schema.fields.push_back(std::move(field));
    return schema;
}

[[nodiscard]] Result<contracts::PayloadSchema> payload_schema_from_file(
    const plugin::GeneratedFile& file) {
    auto decoded = io::parse_json(file.content);
    if (!decoded.ok()) return Result<contracts::PayloadSchema>::Error(decoded.status());
    auto raw = decoded.value();
    if (!raw.is_object()) {
        return Result<contracts::PayloadSchema>::Error(
            app_status(ErrorCode::kJsonSyntax, "installed package schema file is invalid JSON",
                       file.relative_path.generic_string(), "Rebuild and reinstall the package."));
    }
    if (auto canonical = raw.find("canonical_schema");
        canonical != raw.end() && canonical->is_object()) {
        raw = *canonical;
    }
    auto schema = contracts::PayloadSchema::from_json_object(raw);
    if (schema.is_error()) {
        return Result<contracts::PayloadSchema>::Error(app_status(
            ErrorCode::kSchemaViolation, schema.status().message(),
            file.relative_path.generic_string(), "Regenerate the package interface schema."));
    }
    const auto validation = schema.value().validate();
    if (!validation.ok()) {
        return Result<contracts::PayloadSchema>::Error(app_status(
            ErrorCode::kSchemaViolation, validation.diagnostics.front().message,
            file.relative_path.generic_string(), validation.diagnostics.front().suggestion));
    }
    return schema;
}
}  // namespace openocean::app::engine
