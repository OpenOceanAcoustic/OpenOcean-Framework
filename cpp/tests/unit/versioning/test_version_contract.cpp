#include <catch2/catch_test_macros.hpp>

#include "openocean/versioning/semantic_version.hpp"
#include "openocean/versioning/version_contract.hpp"
#include "openocean/versioning/version_lock.hpp"

using namespace openocean;
using namespace openocean::compiler;
using namespace openocean::versioning;

namespace {

PlanPinContract pin(std::string id, std::string schema, std::uint32_t version) {
    PlanPinContract contract;
    contract.pin_id = std::move(id);
    contract.schema_id = std::move(schema);
    contract.contract_version = version;
    contract.type_id = "test.type";
    return contract;
}

PlanNode versioned_node(std::string plugin_version) {
    PlanNode node;
    node.node_id = "node_a";
    node.manifest_node_id = "Adder";
    node.plugin_id = "openocean.test.math";
    node.plugin_version = std::move(plugin_version);
    node.abi_version = "m19";
    node.contract_version = 3;
    node.adapter_id = "adapter.math";
    node.adapter_version = "1.0.0";
    node.outputs.push_back(pin("out", "math.sum", 2));
    return node;
}

}  // namespace

TEST_CASE("M19 Versioning: parses and compares semantic versions", "[unit][versioning][m19]") {
    auto parsed = parse_semantic_version("1.2.3-beta");
    REQUIRE(parsed.ok());
    REQUIRE(parsed.value().major == 1);
    REQUIRE(parsed.value().minor == 2);
    REQUIRE(parsed.value().patch == 3);
    REQUIRE(parsed.value().suffix == "beta");

    auto older = compare_semantic_versions("1.2.3", "1.3.0");
    REQUIRE(older.ok());
    REQUIRE(older.value() < 0);

    auto invalid = parse_semantic_version("1.2");
    REQUIRE(invalid.is_error());
    REQUIRE(invalid.status().field_path() == "version");

    REQUIRE(parsed.value().to_string() == "1.2.3-beta");
    REQUIRE(to_string(CompatibilityStatus::kCompatible) == "compatible");
    REQUIRE(to_string(CompatibilityStatus::kRequiresMigration) == "requires_migration");
    REQUIRE(to_string(CompatibilityStatus::kIncompatible) == "incompatible");
    REQUIRE(to_string(static_cast<CompatibilityStatus>(99)) == "incompatible");
}

TEST_CASE("M19 Versioning: evaluates compatibility without guessing migrations",
          "[unit][versioning][m19][defensive]") {
    CompatibilityRequest compatible;
    compatible.plugin_id = "openocean.test";
    compatible.current_plugin_version = "1.2.0";
    compatible.required_plugin_version = "1.2.0";
    compatible.current_abi_version = "m19";
    compatible.required_abi_version = "m19";
    compatible.schema_id = "payload";
    compatible.current_schema_version = "1.0.0";
    compatible.required_schema_version = "1.0.0";
    auto ok = evaluate_compatibility(compatible);
    REQUIRE(ok.ok());
    REQUIRE(ok.status == CompatibilityStatus::kCompatible);

    auto migration = compatible;
    migration.current_schema_version = "1.1.0";
    auto needs_migration = evaluate_compatibility(migration);
    REQUIRE(needs_migration.ok());
    REQUIRE(needs_migration.status == CompatibilityStatus::kRequiresMigration);

    auto incompatible = compatible;
    incompatible.current_abi_version = "m20";
    auto failed = evaluate_compatibility(incompatible);
    REQUIRE_FALSE(failed.ok());
    REQUIRE(failed.status == CompatibilityStatus::kIncompatible);
}

TEST_CASE("M19 Versioning: rejects malformed versions and incompatible requests",
          "[unit][versioning][m19][defensive]") {
    REQUIRE(parse_semantic_version("").is_error());
    REQUIRE(parse_semantic_version(std::string("1.2.\0", 5)).is_error());
    REQUIRE(parse_semantic_version("1.2.3-").is_error());
    REQUIRE(parse_semantic_version("1.x.3").is_error());
    REQUIRE(parse_semantic_version("1.2.184467440737095516160").is_error());
    REQUIRE(compare_semantic_versions("bad", "1.0.0").is_error());
    REQUIRE(compare_semantic_versions("1.0.0", "bad").is_error());
    REQUIRE(compare_semantic_versions("1.0.0", "1.0.0").value() == 0);
    REQUIRE(compare_semantic_versions("1.0.1", "1.0.0").value() > 0);
    REQUIRE(compare_semantic_versions("1.0.0-a", "1.0.0-b").value() < 0);

    CompatibilityRequest missing;
    auto missing_result = evaluate_compatibility(missing);
    REQUIRE_FALSE(missing_result.ok());

    CompatibilityRequest invalid_plugin;
    invalid_plugin.plugin_id = "p";
    invalid_plugin.current_plugin_version = "bad";
    invalid_plugin.required_plugin_version = "1.0.0";
    auto invalid_plugin_result = evaluate_compatibility(invalid_plugin);
    REQUIRE_FALSE(invalid_plugin_result.ok());

    CompatibilityRequest plugin_major;
    plugin_major.plugin_id = "p";
    plugin_major.current_plugin_version = "2.0.0";
    plugin_major.required_plugin_version = "1.0.0";
    auto plugin_major_result = evaluate_compatibility(plugin_major);
    REQUIRE_FALSE(plugin_major_result.ok());

    CompatibilityRequest schema_missing;
    schema_missing.plugin_id = "p";
    schema_missing.current_plugin_version = "1.0.0";
    schema_missing.required_plugin_version = "1.0.0";
    schema_missing.schema_id = "payload";
    auto schema_missing_result = evaluate_compatibility(schema_missing);
    REQUIRE_FALSE(schema_missing_result.ok());

    auto schema_invalid = schema_missing;
    schema_invalid.current_schema_version = "bad";
    schema_invalid.required_schema_version = "1.0.0";
    auto schema_invalid_result = evaluate_compatibility(schema_invalid);
    REQUIRE_FALSE(schema_invalid_result.ok());

    auto schema_major = schema_missing;
    schema_major.current_schema_version = "2.0.0";
    schema_major.required_schema_version = "1.0.0";
    auto schema_major_result = evaluate_compatibility(schema_major);
    REQUIRE_FALSE(schema_major_result.ok());
}

TEST_CASE("M19 VersionLock: snapshot attributes and cache facts change with plugin version",
          "[unit][versioning][m19][cache]") {
    auto first = make_version_lock(versioned_node("1.0.0"));
    auto second = make_version_lock(versioned_node("1.1.0"));

    REQUIRE(first.plugin_id == "openocean.test.math");
    REQUIRE(first.plugin_version == "1.0.0");
    REQUIRE(first.schemas.size() == 1);
    auto attrs = first.to_snapshot_attributes("version_lock");
    REQUIRE(attrs.at("version_lock.plugin_version") == "1.0.0");
    REQUIRE(attrs.at("version_lock.schema.0.schema_id") == "math.sum");

    cache::FingerprintBuilder left;
    feed_version_lock(left, "node", first);
    auto left_fp = left.finalize_checked();
    REQUIRE(left_fp.ok());

    cache::FingerprintBuilder right;
    feed_version_lock(right, "node", second);
    auto right_fp = right.finalize_checked();
    REQUIRE(right_fp.ok());
    REQUIRE(left_fp.value() != right_fp.value());
}

TEST_CASE("M19 VersionLock: handles empty locks, sets, misses, and semantic schema versions",
          "[unit][versioning][m19][defensive]") {
    VersionLock empty;
    REQUIRE(empty.empty());
    REQUIRE(empty.to_snapshot_attributes("lock").at("lock.schema.count") == "0");

    auto node = versioned_node("1.0.0");
    node.inputs.push_back(pin("empty_schema", "", 1));
    auto lock = make_version_lock(node);
    REQUIRE_FALSE(lock.empty());
    REQUIRE(lock == make_version_lock(node));
    REQUIRE(lock.schemas.size() == 1);

    VersionLockSet set;
    REQUIRE(set.find_node("missing") == nullptr);
    REQUIRE(set.to_snapshot_attributes("locks").at("locks.node.count") == "0");

    ExecutionPlan plan;
    plan.nodes.push_back(node);
    auto locks = make_version_locks(plan);
    REQUIRE(locks.find_node("node_a") != nullptr);
    REQUIRE(locks.to_snapshot_attributes("locks").at("locks.node.count") == "1");

    VersionLock semantic_schema = lock;
    semantic_schema.schemas[0].schema_version = "2.0.0";
    cache::FingerprintBuilder builder;
    feed_version_lock(builder, "semantic", semantic_schema);
    REQUIRE(builder.finalize_checked().ok());

    VersionLock no_plugin = lock;
    no_plugin.plugin_id.clear();
    no_plugin.plugin_version.clear();
    cache::FingerprintBuilder no_plugin_builder;
    feed_version_lock(no_plugin_builder, "node", no_plugin);
    REQUIRE(no_plugin_builder.finalize_checked().ok());
}

TEST_CASE("Shared SemVer grammar preserves precedence and exact identity",
          "[structured][versioning]") {
    REQUIRE(compare_semantic_versions("1.0.0-alpha.2", "1.0.0-alpha.10").value() < 0);
    REQUIRE(compare_semantic_versions("1.0.0-alpha.10", "1.0.0").value() < 0);
    REQUIRE(compare_semantic_versions("1.0.0+one", "1.0.0+two").value() == 0);
    REQUIRE(parse_semantic_version("1.0.0+one").value().to_string() == "1.0.0+one");
    REQUIRE_FALSE(parse_semantic_version("1.0.0-alpha.01").ok());
    auto requirement = parse_version_requirement(">=1.0.0 <2.0.0");
    REQUIRE(requirement.ok());
    REQUIRE(requirement.value().matches(parse_semantic_version_value("1.5.0").value()));
    REQUIRE_FALSE(requirement.value().matches(parse_semantic_version_value("2.0.0").value()));
}
