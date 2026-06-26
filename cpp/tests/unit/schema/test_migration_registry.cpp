#include "openocean/schema/migration_registry.hpp"

#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>

#include <stdexcept>

using namespace openocean;
using namespace openocean::schema;

namespace {

SchemaMigration migration_step(std::string from, std::string to, std::string field, int value) {
    SchemaMigration migration;
    migration.schema_id = "math.payload";
    migration.from_version = std::move(from);
    migration.to_version = std::move(to);
    migration.migrate = [field = std::move(field), value](const nlohmann::json& payload) {
        auto out = payload;
        out[field] = value;
        return Result<nlohmann::json>::Ok(std::move(out));
    };
    return migration;
}

}  // namespace

TEST_CASE("M19 MigrationRegistry: migrates through explicit registered chain",
          "[unit][schema][m19]") {
    MigrationRegistry registry;
    REQUIRE(registry.register_migration(migration_step("1.0.0", "1.1.0", "b", 2)).ok());
    REQUIRE(registry.register_migration(migration_step("1.1.0", "1.2.0", "c", 3)).ok());

    nlohmann::json payload{{"a", 1}};
    auto migrated = registry.migrate("math.payload", "1.0.0", "1.2.0", payload);

    REQUIRE(migrated.ok());
    REQUIRE(migrated.value().at("a") == 1);
    REQUIRE(migrated.value().at("b") == 2);
    REQUIRE(migrated.value().at("c") == 3);
}

TEST_CASE("M19 MigrationRegistry: rejects missing and duplicate migration paths",
          "[unit][schema][m19][defensive]") {
    MigrationRegistry registry;
    auto step = migration_step("1.0.0", "1.1.0", "b", 2);
    REQUIRE(registry.register_migration(step).ok());
    REQUIRE(registry.register_migration(step).is_error());

    auto missing = registry.migrate("math.payload", "1.0.0", "2.0.0", nlohmann::json::object());
    REQUIRE(missing.is_error());
    REQUIRE(missing.status().code() == ErrorCode::kPluginVersionMismatch);

    SchemaMigration invalid;
    invalid.schema_id = "math.payload";
    invalid.from_version = "1.0.0";
    invalid.to_version = "1.0.0";
    REQUIRE(registry.register_migration(std::move(invalid)).is_error());

    auto bad_request = registry.migrate("", "1.0.0", "1.1.0", nlohmann::json::object());
    REQUIRE(bad_request.is_error());

    nlohmann::json same{{"a", 1}};
    auto same_version = registry.migrate("math.payload", "1.0.0", "1.0.0", same);
    REQUIRE(same_version.ok());
    REQUIRE(same_version.value() == same);
}

TEST_CASE("M19 MigrationRegistry: rejects nondeterministic and throwing migrations",
          "[unit][schema][m19][defensive]") {
    MigrationRegistry registry;
    bool flip = false;
    SchemaMigration nondeterministic;
    nondeterministic.schema_id = "math.payload";
    nondeterministic.from_version = "1.0.0";
    nondeterministic.to_version = "1.1.0";
    nondeterministic.migrate = [&flip](const nlohmann::json& payload) {
        auto out = payload;
        out["flip"] = flip;
        flip = !flip;
        return Result<nlohmann::json>::Ok(std::move(out));
    };
    REQUIRE(registry.register_migration(std::move(nondeterministic)).ok());

    auto nondet = registry.migrate("math.payload", "1.0.0", "1.1.0", nlohmann::json::object());
    REQUIRE(nondet.is_error());
    REQUIRE(nondet.status().code() == ErrorCode::kSchemaViolation);

    MigrationRegistry throwing_registry;
    SchemaMigration throwing;
    throwing.schema_id = "math.payload";
    throwing.from_version = "1.0.0";
    throwing.to_version = "1.1.0";
    throwing.migrate = [](const nlohmann::json&) -> Result<nlohmann::json> {
        throw std::runtime_error("boom");
    };
    REQUIRE(throwing_registry.register_migration(std::move(throwing)).ok());

    auto thrown = throwing_registry.migrate("math.payload", "1.0.0", "1.1.0",
                                            nlohmann::json::object());
    REQUIRE(thrown.is_error());
    REQUIRE(thrown.status().code() == ErrorCode::kPluginError);

    MigrationRegistry result_error_registry;
    SchemaMigration result_error;
    result_error.schema_id = "math.payload";
    result_error.from_version = "1.0.0";
    result_error.to_version = "1.1.0";
    result_error.migrate = [](const nlohmann::json&) {
        return Result<nlohmann::json>::Error(Status::Error(ErrorCode::kSchemaViolation,
                                                           "bad migration"));
    };
    REQUIRE(result_error_registry.register_migration(std::move(result_error)).ok());
    auto returned_error = result_error_registry.migrate("math.payload", "1.0.0", "1.1.0",
                                                        nlohmann::json::object());
    REQUIRE(returned_error.is_error());
    REQUIRE(returned_error.status().code() == ErrorCode::kSchemaViolation);

    MigrationRegistry unknown_throw_registry;
    SchemaMigration unknown_throw;
    unknown_throw.schema_id = "math.payload";
    unknown_throw.from_version = "1.0.0";
    unknown_throw.to_version = "1.1.0";
    unknown_throw.migrate = [](const nlohmann::json&) -> Result<nlohmann::json> {
        throw 7;
    };
    REQUIRE(unknown_throw_registry.register_migration(std::move(unknown_throw)).ok());
    auto unknown = unknown_throw_registry.migrate("math.payload", "1.0.0", "1.1.0",
                                                  nlohmann::json::object());
    REQUIRE(unknown.is_error());
    REQUIRE(unknown.status().code() == ErrorCode::kPluginError);
}
