#include "openocean/app/openocean_engine.hpp"

#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <filesystem>

using namespace openocean;

namespace {

struct TempRoot {
    TempRoot() {
        path = std::filesystem::temp_directory_path() /
               ("openocean_engine_project_" + std::to_string(
                    std::chrono::steady_clock::now().time_since_epoch().count()));
    }
    ~TempRoot() { std::error_code ec; std::filesystem::remove_all(path, ec); }
    std::filesystem::path path;
};

project::BlueprintAsset asset_fixture(const project::AssetId& asset_id) {
    blueprint::Graph graph;
    graph.id = "engine.project.graph";
    blueprint::Node node;
    node.id = "value";
    node.manifest_node_id = "Builtin.Value.Number";
    REQUIRE(graph.add_node(std::move(node)));
    project::BlueprintAsset asset;
    asset.asset_id = asset_id;
    asset.display_name = "Main";
    asset.document = blueprint::BlueprintDocument::from_graph(std::move(graph)).value();
    return asset;
}

}  // namespace

TEST_CASE("OpenOceanEngine binds sessions to durable project transactions",
          "[unit][app][project][transaction]") {
    TempRoot temp;
    app::EngineConfig config;
    config.workspace_root = temp.path / "workspace";
    config.plugin_store_root = temp.path / "plugins";
    config.cache_root = temp.path / "cache";
    config.snapshot_root = temp.path / "snapshots";
    config.report_root = temp.path / "reports";
    config.process_pool_root = temp.path / "process";
    app::OpenOceanEngine engine(config);

    auto project_summary = engine.create_project(temp.path / "project", "demo");
    REQUIRE(project_summary.ok());
    auto asset_id = project::AssetId::generate().value();
    auto transaction_id = project::AssetId::generate().value();
    project::BlueprintTransaction create;
    create.transaction_id = transaction_id;
    create.author = "tester";
    create.expected_sequence = 0;
    project::AssetCommand command;
    command.kind = project::AssetCommandKind::kCreate;
    command.asset_id = asset_id;
    command.relative_path = "Assets/Blueprints/main.oobp.json";
    command.asset = asset_fixture(asset_id);
    create.commands.push_back(std::move(command));
    REQUIRE(engine.apply_blueprint_transaction(project_summary.value().project_id,
                                               std::move(create)).ok());

    REQUIRE(engine.create_session("project.session").ok());
    REQUIRE(engine.bind_session_to_asset("project.session",
                                         project_summary.value().project_id,
                                         asset_id).ok());
    app::GraphPatch patch;
    patch.expected_revision = 0;
    app::GraphPatchOperation payload;
    payload.kind = app::GraphPatchKind::kSetNodePayloadJson;
    payload.node_id = "value";
    payload.payload_json = R"({"value":9})";
    patch.operations.push_back(std::move(payload));
    REQUIRE(engine.apply_graph_patch("project.session", patch).ok());

    auto document = blueprint::BlueprintDocument::from_json(
        engine.export_blueprint_document_json("project.session").value()).value();
    REQUIRE(document.node_payloads.at("value").at("value") == 9);
    REQUIRE(engine.project_history(project_summary.value().project_id).value().size() == 2);
    REQUIRE(engine.undo_project_transaction(project_summary.value().project_id, "tester").ok());
    document = blueprint::BlueprintDocument::from_json(
        engine.export_blueprint_document_json("project.session").value()).value();
    REQUIRE(document.node_payloads.empty());
    REQUIRE(engine.redo_project_transaction(project_summary.value().project_id, "tester").ok());
    document = blueprint::BlueprintDocument::from_json(
        engine.export_blueprint_document_json("project.session").value()).value();
    REQUIRE(document.node_payloads.at("value").at("value") == 9);
    REQUIRE(engine.list_blueprint_assets(project_summary.value().project_id).value().size() == 1);
    REQUIRE(engine.save_project_checkpoint(project_summary.value().project_id).ok());
}

TEST_CASE("OpenOceanEngine autosaves at the configured transaction threshold and refreshes recovered sessions",
          "[unit][app][project][autosave][recovery]") {
    TempRoot temp;
    app::EngineConfig config;
    config.workspace_root = temp.path / "workspace";
    config.plugin_store_root = temp.path / "plugins";
    config.snapshot_root = temp.path / "snapshots";
    config.project_autosave_interval = std::chrono::hours(1);
    config.project_autosave_transaction_threshold = 1;
    app::OpenOceanEngine engine(config);

    const auto project_summary = engine.create_project(temp.path / "project", "autosave").value();
    const auto asset_id = project::AssetId::generate().value();
    project::BlueprintTransaction create;
    create.transaction_id = project::AssetId::generate().value();
    create.author = "tester";
    create.expected_sequence = 0;
    project::AssetCommand create_command;
    create_command.kind = project::AssetCommandKind::kCreate;
    create_command.asset_id = asset_id;
    create_command.relative_path = "Assets/Blueprints/main.oobp.json";
    create_command.asset = asset_fixture(asset_id);
    create.commands.push_back(std::move(create_command));
    REQUIRE(engine.apply_blueprint_transaction(project_summary.project_id, std::move(create)).ok());
    auto candidates = engine.project_recovery_candidates(project_summary.project_id).value();
    REQUIRE(candidates.size() == 1);

    REQUIRE(engine.create_session("autosave.session").ok());
    REQUIRE(engine.bind_session_to_asset("autosave.session", project_summary.project_id, asset_id).ok());
    app::GraphPatch patch;
    patch.expected_revision = 0;
    app::GraphPatchOperation payload;
    payload.kind = app::GraphPatchKind::kSetNodePayloadJson;
    payload.node_id = "value";
    payload.payload_json = R"({"value":8})";
    patch.operations.push_back(std::move(payload));
    REQUIRE(engine.apply_graph_patch("autosave.session", patch).ok());

    REQUIRE(engine.recover_blueprint_asset(project_summary.project_id,
                                           candidates.front().candidate_id,
                                           "tester").ok());
    const auto document = blueprint::BlueprintDocument::from_json(
        engine.export_blueprint_document_json("autosave.session").value()).value();
    REQUIRE(document.node_payloads.empty());
    const auto status = engine.project_status(project_summary.project_id).value();
    REQUIRE(status.autosave_healthy);
    REQUIRE(status.transactions_since_autosave == 0);
}
