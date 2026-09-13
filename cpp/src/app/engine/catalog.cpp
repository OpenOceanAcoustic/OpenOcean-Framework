#include "openocean/app/openocean_engine.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <deque>
#include <mutex>
#include <nlohmann/json.hpp>
#include <optional>
#include <set>
#include <thread>
#include <tuple>
#include <unordered_map>
#include <unordered_set>
#include <utility>

#include "../composite_package_service.hpp"
#include "openocean/command/command_runtime.hpp"
#include "openocean/compiler/blueprint_program_compiler.hpp"
#include "openocean/hashing/hash_builder.hpp"
#include "openocean/nodes/builtin_nodes.hpp"
#include "openocean/process/process_pool.hpp"
#include "openocean/process/protocol_worker_runtime.hpp"
#include "openocean/provenance/provenance_writer.hpp"
#include "openocean/report/html_report.hpp"
#include "openocean/resource/atomic_file_writer.hpp"
#include "openocean/resource/failure_artifact_materializer.hpp"

#include "diagnostics.hpp"
#include "snapshot.hpp"
#include "document.hpp"
#include "catalog.hpp"
#include "resources.hpp"
#include "templates.hpp"
#include "bindings.hpp"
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
    auto raw = Json::parse(file.content, nullptr, false);
    if (!raw.is_object()) {
        return Result<contracts::PayloadSchema>::Error(
            app_status(ErrorCode::kJsonSyntax, "installed package schema file is invalid JSON",
                       file.relative_path.generic_string(), "Rebuild and reinstall the package."));
    }
    if (auto canonical = raw.find("canonical_schema");
        canonical != raw.end() && canonical->is_object()) {
        raw = *canonical;
    }
    auto schema = contracts::PayloadSchema::from_json(raw.dump());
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
