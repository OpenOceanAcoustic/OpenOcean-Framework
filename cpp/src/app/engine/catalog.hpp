#pragma once
#include <nlohmann/json.hpp>

#include "openocean/app/openocean_engine.hpp"
#include "openocean/process/process_pool.hpp"
#include "openocean/resource/failure_artifact_materializer.hpp"
namespace openocean::app::engine {
namespace fs = std::filesystem;
using Json = nlohmann::ordered_json;
struct ProductCompileCatalog {
    compiler::CompileOptions options;
    types::TypeRegistry types;
};
[[nodiscard]] contracts::PayloadSchema builtin_payload_schema(std::string schema_id,
                                                              std::string field_id);
[[nodiscard]] Result<contracts::PayloadSchema> payload_schema_from_file(
    const plugin::GeneratedFile& file);
}  // namespace openocean::app::engine
