#include "openocean/schema/registry.hpp"
#include "openocean/schema/validator.hpp"

#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>

using namespace openocean::schema;

namespace {

Schema source_schema() {
    Schema schema;
    schema.name = "SourceState";
    schema.version = 1;
    schema.description = "Minimal source contract";
    schema.fields.push_back(Field{.name = "source_id", .type = FieldType::kString, .required = true});
    schema.fields.push_back(Field{.name = "active", .type = FieldType::kBool, .required = true});
    schema.fields.push_back(Field{.name = "source_level_db", .type = FieldType::kFloat64, .required = true, .unit = "dB"});
    return schema;
}

}  // namespace

TEST_CASE("Schema: JSON round-trip preserves fields", "[unit][schema]") {
    auto schema = source_schema();
    auto parsed = Schema::from_json(schema.to_json());

    REQUIRE(parsed == schema);
    REQUIRE(parsed.find_field("source_level_db") != nullptr);
    REQUIRE(parsed.find_field("missing") == nullptr);
}

TEST_CASE("Schema: nlohmann ADL conversion preserves fields", "[unit][schema]") {
    auto schema = source_schema();
    nlohmann::json json = schema;
    auto parsed = json.get<Schema>();

    REQUIRE(parsed == schema);
}

TEST_CASE("SchemaValidator: accepts matching JSON object", "[unit][schema]") {
    SchemaValidator validator;
    auto result = validator.validate_json(
        source_schema(),
        R"({"source_id":"src-1","active":true,"source_level_db":172.5})");

    REQUIRE(result.ok());
    REQUIRE(result.diagnostics.empty());
}

TEST_CASE("SchemaValidator: reports missing required field with field path", "[unit][schema]") {
    SchemaValidator validator;
    auto result = validator.validate_json(source_schema(), R"({"active":true,"source_level_db":172.5})");

    REQUIRE_FALSE(result.ok());
    REQUIRE(result.diagnostics.size() == 1);
    REQUIRE(result.diagnostics[0].field_path == "source_id");
    REQUIRE(result.diagnostics[0].code == "OO-SCHEMA-JSON-002");
}

TEST_CASE("SchemaValidator: reports type mismatch with suggestion", "[unit][schema]") {
    SchemaValidator validator;
    auto result = validator.validate_json(
        source_schema(),
        R"({"source_id":"src-1","active":"yes","source_level_db":172.5})");

    REQUIRE_FALSE(result.ok());
    REQUIRE(result.diagnostics.size() == 1);
    REQUIRE(result.diagnostics[0].field_path == "active");
    REQUIRE(result.diagnostics[0].suggestion.find("bool") != std::string::npos);
}

TEST_CASE("SchemaRegistry: rejects duplicate names", "[unit][schema]") {
    SchemaRegistry registry;
    REQUIRE(registry.register_schema(source_schema()).ok());

    auto duplicate = registry.register_schema(source_schema());
    REQUIRE_FALSE(duplicate.ok());
    REQUIRE(registry.size() == 1);
    REQUIRE(registry.find("SourceState") != nullptr);
}

TEST_CASE("SchemaValidator: rejects invalid schema shape", "[unit][schema]") {
    Schema invalid;
    invalid.fields.push_back(Field{.name = "dup", .type = FieldType::kString, .required = true});
    invalid.fields.push_back(Field{.name = "dup", .type = FieldType::kFloat64, .required = true});

    SchemaValidator validator;
    auto result = validator.validate_schema(invalid);

    REQUIRE_FALSE(result.ok());
    REQUIRE(result.diagnostics.size() >= 2);
}
