#include "openocean/cli/cli.hpp"
#include "openocean/plugin/hot_reload.hpp"
#include "openocean/provenance/provenance_writer.hpp"
#include "openocean/schema/migration_registry.hpp"

#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

using namespace openocean;

namespace {

struct TempRoot {
    TempRoot() {
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        path = std::filesystem::temp_directory_path() /
               ("openocean_m20_e2e_" + std::to_string(stamp));
        std::filesystem::create_directories(path);
    }

    ~TempRoot() {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
    }

    std::filesystem::path path;
};

std::filesystem::path cpp_root() {
    auto file = std::filesystem::absolute(std::filesystem::path(__FILE__));
    return file.parent_path().parent_path().parent_path().parent_path();
}
std::string read_text(const std::filesystem::path& path) {
    std::ifstream file(path, std::ios::binary);
    REQUIRE(file.is_open());
    std::ostringstream buffer;
    buffer << file.rdbuf();
    return buffer.str();
}

void write_text(const std::filesystem::path& path, std::string_view text) {
    std::ofstream file(path, std::ios::binary);
    REQUIRE(file.is_open());
    file << text;
}

nlohmann::json parse_json(std::string_view text) {
    auto json = nlohmann::json::parse(text, nullptr, false);
    REQUIRE_FALSE(json.is_discarded());
    return json;
}

int invoke_cli(const std::vector<std::string>& args, std::string& out, std::string& err) {
    std::vector<const char*> raw_args;
    raw_args.reserve(args.size());
    for (const auto& arg : args) raw_args.push_back(arg.c_str());

    std::ostringstream stdout_stream;
    std::ostringstream stderr_stream;
    const int exit_code = cli::run(static_cast<int>(raw_args.size()),
                                   raw_args.data(),
                                   cli::CliStreams{&stdout_stream, &stderr_stream});
    out = stdout_stream.str();
    err = stderr_stream.str();
    return exit_code;
}

provenance::RunSnapshot read_snapshot(const std::filesystem::path& path) {
    provenance::ProvenanceWriter writer;
    auto snapshot = writer.read_json(path);
    REQUIRE(snapshot.ok());
    return std::move(snapshot).value();
}

const provenance::NodeExecutionRecord* find_node(const provenance::RunSnapshot& snapshot,
                                                 std::string_view node_id) {
    const auto it = std::find_if(snapshot.nodes.begin(), snapshot.nodes.end(), [&](const auto& node) {
        return node.node_id == node_id;
    });
    return it == snapshot.nodes.end() ? nullptr : &(*it);
}

std::string attr_or(const provenance::NodeExecutionRecord& node,
                    std::string_view key,
                    std::string fallback = {}) {
    const auto it = node.attributes.find(std::string(key));
    return it == node.attributes.end() ? std::move(fallback) : it->second;
}

std::size_t cache_outcome_count(const provenance::RunSnapshot& snapshot,
                                std::string_view outcome) {
    return static_cast<std::size_t>(std::count_if(snapshot.cache_records.begin(),
                                                 snapshot.cache_records.end(),
                                                 [&](const auto& record) {
        return record.outcome == outcome;
    }));
}

bool has_cache_hit(const provenance::RunSnapshot& snapshot) {
    return cache_outcome_count(snapshot, "hit") > 0 ||
           std::any_of(snapshot.nodes.begin(), snapshot.nodes.end(), [](const auto& node) {
        return node.skipped_by_cache;
    });
}

nlohmann::json stable_snapshot_summary(const provenance::RunSnapshot& snapshot) {
    std::vector<const provenance::NodeExecutionRecord*> nodes;
    nodes.reserve(snapshot.nodes.size());
    for (const auto& node : snapshot.nodes) nodes.push_back(&node);
    std::sort(nodes.begin(), nodes.end(), [](const auto* lhs, const auto* rhs) {
        return lhs->node_id < rhs->node_id;
    });

    nlohmann::json node_json = nlohmann::json::array();
    for (const auto* node : nodes) {
        node_json.push_back({
            {"node_id", node->node_id},
            {"manifest_node_id", node->manifest_node_id},
            {"plugin_id", node->plugin_id},
            {"completed", node->completed},
            {"skipped_by_cache", node->skipped_by_cache},
            {"version_lock.plugin_version", attr_or(*node, "version_lock.plugin_version")},
            {"version_lock.abi_version", attr_or(*node, "version_lock.abi_version")},
        });
    }

    return {
        {"metadata", {
            {"graph_id", snapshot.metadata.graph_id},
            {"workflow_name", snapshot.metadata.workflow_name},
            {"outcome", std::string(provenance::to_string(snapshot.metadata.outcome))},
        }},
        {"node_count", snapshot.nodes.size()},
        {"nodes", std::move(node_json)},
        {"cache", {
            {"hit", cache_outcome_count(snapshot, "hit")},
            {"miss", cache_outcome_count(snapshot, "miss")},
        }},
        {"snapshot_attribute_count", snapshot.attributes.size()},
        {"version_lock.node.count", snapshot.attributes.at("version_lock.node.count")},
    };
}

plugin::PluginManifest hot_reload_manifest(std::string version) {
    plugin::NodeManifest node;
    node.id = "M20Adder";
    node.display_name = "M20 Adder";
    node.output_schemas = {"example.arithmetic.sum_result.v1"};
    node.input_modes = {plugin::InputMode::kMemory};
    node.streaming_modes = {plugin::StreamingMode::kNone};

    plugin::PluginManifest manifest;
    manifest.plugin_id = "openocean.m20.e2e";
    manifest.name = "M20 E2E";
    manifest.version = std::move(version);
    manifest.abi_version = "m19";
    manifest.nodes.push_back(std::move(node));
    return manifest;
}

schema::SchemaMigration migration_step(std::string from, std::string to) {
    schema::SchemaMigration migration;
    migration.schema_id = "m20.payload";
    migration.from_version = std::move(from);
    migration.to_version = std::move(to);
    migration.migrate = [](const nlohmann::json& payload) {
        auto out = payload;
        out["migrated"] = true;
        return Result<nlohmann::json>::Ok(std::move(out));
    };
    return migration;
}

}  // namespace

TEST_CASE("M20 E2E smoke gate: CLI validate, run, report, and golden summary",
          "[unit][e2e][m20][smoke][cli][report]") {
    TempRoot temp;
    const auto root = cpp_root();
    const auto graph_path = root / "examples" / "e2e" / "minimal_arithmetic_graph.json";
    const auto golden_path = root / "testdata" / "golden" / "m20_minimal_arithmetic_summary.json";
    const auto cache_root = temp.path / "cache";
    const auto first_snapshot_path = temp.path / "first_snapshot.json";
    const auto second_snapshot_path = temp.path / "second_snapshot.json";
    const auto html_path = temp.path / "report.html";

    REQUIRE(std::filesystem::is_regular_file(graph_path));
    REQUIRE(std::filesystem::is_regular_file(golden_path));

    std::string out;
    std::string err;
    REQUIRE(invoke_cli({"openocean_cli",
                        "validate",
                        graph_path.string(),
                        "--enable-example-executors"}, out, err) == 0);
    REQUIRE(err.empty());
    auto validate_json = parse_json(out);
    REQUIRE(validate_json.at("ok").get<bool>());
    REQUIRE(validate_json.at("plan").at("node_count").get<std::size_t>() == 2);

    REQUIRE(invoke_cli({"openocean_cli",
                        "run",
                        graph_path.string(),
                        "--snapshot",
                        first_snapshot_path.string(),
                        "--cache-root",
                        cache_root.string(),
                        "--run-id",
                        "m20-smoke-run-1<script>alert(1)</script>",
                        "--enable-example-executors"}, out, err) == 0);
    REQUIRE(err.empty());
    auto first_run_json = parse_json(out);
    REQUIRE(first_run_json.at("ok").get<bool>());
    REQUIRE(first_run_json.at("execution").at("all_succeeded").get<bool>());

    const auto first_snapshot = read_snapshot(first_snapshot_path);
    REQUIRE(first_snapshot.metadata.run_id == "m20-smoke-run-1<script>alert(1)</script>");
    REQUIRE(first_snapshot.metadata.outcome == provenance::RunOutcome::kSucceeded);
    REQUIRE(first_snapshot.attributes.at("language.frame.count") == "0");
    REQUIRE(stable_snapshot_summary(first_snapshot) == parse_json(read_text(golden_path)));

    REQUIRE(invoke_cli({"openocean_cli",
                        "report",
                        first_snapshot_path.string(),
                        "--html",
                        html_path.string()}, out, err) == 0);
    REQUIRE(err.empty());
    const auto html = read_text(html_path);
    REQUIRE(html.find("OpenOcean RunSnapshot Report") != std::string::npos);
    REQUIRE(html.find("version_lock.plugin_version=1.0.0") != std::string::npos);
    REQUIRE(html.find("m20-smoke-run-1&lt;script&gt;alert(1)&lt;/script&gt;") != std::string::npos);
    REQUIRE(html.find("m20-smoke-run-1<script>alert(1)</script>") == std::string::npos);

    REQUIRE(invoke_cli({"openocean_cli",
                        "run",
                        graph_path.string(),
                        "--snapshot",
                        second_snapshot_path.string(),
                        "--cache-root",
                        cache_root.string(),
                        "--run-id",
                        "m20-smoke-run-2",
                        "--enable-example-executors"}, out, err) == 0);
    REQUIRE(err.empty());
    auto second_run_json = parse_json(out);
    REQUIRE(second_run_json.at("ok").get<bool>());
    REQUIRE(second_run_json.at("execution").at("skipped_by_cache").get<std::size_t>() >= 1);

    const auto second_snapshot = read_snapshot(second_snapshot_path);
    REQUIRE(second_snapshot.metadata.outcome == provenance::RunOutcome::kSucceeded);
    REQUIRE(has_cache_hit(second_snapshot));
}

TEST_CASE("M20 E2E full gate: mapping, version facts, migration, hot reload, and failures",
          "[unit][e2e][m20][cli][cache][snapshot][defensive]") {
    TempRoot temp;
    const auto root = cpp_root();
    const auto mapping_graph_path = root / "examples" / "e2e" / "mapping_pipeline_graph.json";
    const auto mapping_snapshot_path = temp.path / "mapping_snapshot.json";
    const auto mapping_report_path = temp.path / "mapping_report.html";

    std::string out;
    std::string err;
    REQUIRE(invoke_cli({"openocean_cli",
                        "run",
                        mapping_graph_path.string(),
                        "--snapshot",
                        mapping_snapshot_path.string(),
                        "--cache-root",
                        (temp.path / "mapping_cache").string(),
                        "--run-id",
                        "m20-mapping-run",
                        "--enable-example-executors"}, out, err) == 0);
    REQUIRE(err.empty());

    const auto mapping_snapshot = read_snapshot(mapping_snapshot_path);
    const auto* consumer = find_node(mapping_snapshot, "consumer");
    REQUIRE(consumer != nullptr);
    REQUIRE(consumer->completed);
    REQUIRE(attr_or(*consumer, "connection.e_payload.resolution") == "declarative_mapping");
    REQUIRE(attr_or(*consumer, "connection.e_payload.materialized") == "true");
    REQUIRE(attr_or(*consumer, "connection.e_payload.field_bindings.0.mapping.0.kind") == "select");
    REQUIRE(attr_or(*consumer, "connection.e_payload.field_bindings.0.mapping.1.kind") == "scale");
    REQUIRE(attr_or(*consumer, "connection.e_payload.field_bindings.0.mapping.2.kind") == "offset");
    REQUIRE(attr_or(*consumer, "connection.e_payload.field_bindings.1.mapping.0.kind") == "default_value");
    REQUIRE(attr_or(*consumer, "connection.e_payload.upstream_schema_version") == "1.0.0");
    REQUIRE(attr_or(*consumer, "connection.e_payload.downstream_schema_version") == "1.0.0");
    REQUIRE(attr_or(*consumer, "version_lock.plugin_version") == "1.0.0");
    REQUIRE(attr_or(*consumer, "version_lock.abi_version") == "m19");

    REQUIRE(invoke_cli({"openocean_cli",
                        "report",
                        mapping_snapshot_path.string(),
                        "--html",
                        mapping_report_path.string()}, out, err) == 0);
    REQUIRE(err.empty());
    const auto mapping_html = read_text(mapping_report_path);
    REQUIRE(mapping_html.find("connection.e_payload.field_bindings.0.mapping.1.kind=scale") !=
            std::string::npos);
    REQUIRE(mapping_html.find("version_lock.plugin_version=1.0.0") != std::string::npos);

    schema::MigrationRegistry migrations;
    REQUIRE(migrations.register_migration(migration_step("1.0.0", "1.1.0")).ok());
    auto migrated = migrations.migrate("m20.payload",
                                       "1.0.0",
                                       "1.1.0",
                                       nlohmann::json{{"value", 2}});
    REQUIRE(migrated.ok());
    REQUIRE(migrated.value().at("migrated").get<bool>());
    auto missing_migration = migrations.migrate("m20.payload",
                                                "1.0.0",
                                                "2.0.0",
                                                nlohmann::json::object());
    REQUIRE(missing_migration.is_error());
    REQUIRE(missing_migration.status().code() == ErrorCode::kPluginVersionMismatch);

    plugin::HotReloadManager reloads;
    REQUIRE(reloads.install_generation({hot_reload_manifest("1.0.0")}).ok());
    const auto old_generation = reloads.acquire_generation();
    REQUIRE(reloads.install_generation({hot_reload_manifest("1.1.0")}).ok());
    const auto new_generation = reloads.acquire_generation();
    REQUIRE(old_generation->generation == 1);
    REQUIRE(new_generation->generation == 2);
    REQUIRE(old_generation->find_manifest("openocean.m20.e2e", "1.0.0") != nullptr);
    REQUIRE(old_generation->find_manifest("openocean.m20.e2e", "1.1.0") == nullptr);
    REQUIRE(new_generation->find_manifest("openocean.m20.e2e", "1.1.0") != nullptr);
    REQUIRE(reloads.events().back().previous_generation == 1);
    REQUIRE(reloads.events().back().new_generation == 2);

    const auto minimal_graph_path = root / "examples" / "e2e" / "minimal_arithmetic_graph.json";
    const auto unknown_executor_snapshot = temp.path / "unknown_executor_snapshot.json";
    REQUIRE(invoke_cli({"openocean_cli",
                        "run",
                        minimal_graph_path.string(),
                        "--snapshot",
                        unknown_executor_snapshot.string()}, out, err) != 0);
    const auto unknown_executor_json = parse_json(out);
    REQUIRE_FALSE(unknown_executor_json.at("ok").get<bool>());
    REQUIRE(unknown_executor_json.at("stage").get<std::string>() == "runtime");
    REQUIRE(unknown_executor_json.at("diagnostics").dump().find("OO-RUNTIME-EXECUTOR-001") !=
            std::string::npos);

    auto bad_graph = parse_json(read_text(minimal_graph_path));
    bad_graph["edges"][0]["to_node_id"] = "missing_node";
    const auto bad_graph_path = temp.path / "bad_graph.json";
    write_text(bad_graph_path, bad_graph.dump());
    REQUIRE(invoke_cli({"openocean_cli",
                        "validate",
                        bad_graph_path.string(),
                        "--enable-example-executors"}, out, err) != 0);
    const auto bad_graph_json = parse_json(out);
    REQUIRE_FALSE(bad_graph_json.at("ok").get<bool>());
    REQUIRE(bad_graph_json.at("stage").get<std::string>() == "compile");
    REQUIRE(bad_graph_json.at("diagnostics").dump().find("OO-BLUEPRINT-EDGE-004") !=
            std::string::npos);
}
