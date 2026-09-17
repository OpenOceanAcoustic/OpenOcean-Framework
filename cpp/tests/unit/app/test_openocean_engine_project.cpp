#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <chrono>
#include <filesystem>

#include "openocean/app/openocean_engine.hpp"

using namespace openocean;

namespace {

struct TempRoot {
    TempRoot() {
        path = std::filesystem::temp_directory_path() /
               ("openocean_engine_project_" +
                std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    }
    ~TempRoot() {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
    }
    std::filesystem::path path;
};

project::BlueprintAsset asset_fixture(const project::AssetId& asset_id) {
    blueprint::Graph graph;
    graph.id = "engine.project.graph";
    blueprint::Node node;
    node.id = "value";
    node.manifest_node_id = "Builtin.Value.Number";
    node.activation_mode = blueprint::NodeActivationMode::kPureData;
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
    REQUIRE(
        engine.apply_blueprint_transaction(project_summary.value().project_id, std::move(create))
            .ok());

    REQUIRE(engine.create_session("project.session").ok());
    REQUIRE(
        engine
            .bind_session_to_asset("project.session", project_summary.value().project_id, asset_id)
            .ok());
    app::GraphPatch patch;
    patch.expected_revision = 0;
    app::GraphPatchOperation payload;
    payload.kind = app::GraphPatchKind::kSetNodePayloadJson;
    payload.node_id = "value";
    payload.payload_json = R"({"value":9})";
    patch.operations.push_back(std::move(payload));
    REQUIRE(engine.apply_graph_patch("project.session", patch).ok());

    auto document = blueprint::BlueprintDocument::from_json(
                        engine.export_blueprint_document_json("project.session").value())
                        .value();
    REQUIRE(document.node_payloads.at("value").at("value") == 9);
    REQUIRE(engine.project_history(project_summary.value().project_id).value().size() == 2);
    REQUIRE(engine.undo_project_transaction(project_summary.value().project_id, "tester").ok());
    document = blueprint::BlueprintDocument::from_json(
                   engine.export_blueprint_document_json("project.session").value())
                   .value();
    REQUIRE(document.node_payloads.empty());
    REQUIRE(engine.redo_project_transaction(project_summary.value().project_id, "tester").ok());
    document = blueprint::BlueprintDocument::from_json(
                   engine.export_blueprint_document_json("project.session").value())
                   .value();
    REQUIRE(document.node_payloads.at("value").at("value") == 9);
    REQUIRE(engine.list_blueprint_assets(project_summary.value().project_id).value().size() == 1);
    REQUIRE(engine.save_project_checkpoint(project_summary.value().project_id).ok());
}

TEST_CASE(
    "OpenOceanEngine autosaves at the configured transaction threshold and refreshes recovered "
    "sessions",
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
    REQUIRE(engine.bind_session_to_asset("autosave.session", project_summary.project_id, asset_id)
                .ok());
    app::GraphPatch patch;
    patch.expected_revision = 0;
    app::GraphPatchOperation payload;
    payload.kind = app::GraphPatchKind::kSetNodePayloadJson;
    payload.node_id = "value";
    payload.payload_json = R"({"value":8})";
    patch.operations.push_back(std::move(payload));
    REQUIRE(engine.apply_graph_patch("autosave.session", patch).ok());

    REQUIRE(engine
                .recover_blueprint_asset(project_summary.project_id,
                                         candidates.front().candidate_id, "tester")
                .ok());
    const auto document = blueprint::BlueprintDocument::from_json(
                              engine.export_blueprint_document_json("autosave.session").value())
                              .value();
    REQUIRE(document.node_payloads.empty());
    const auto status = engine.project_status(project_summary.project_id).value();
    REQUIRE(status.autosave_healthy);
    REQUIRE(status.transactions_since_autosave == 0);
}

TEST_CASE("OpenOceanEngine typed asset facade preserves journal and stable AssetId",
          "[unit][app][project][asset][typed]") {
    TempRoot temp;
    app::EngineConfig config;
    config.workspace_root = temp.path / "workspace";
    config.plugin_store_root = temp.path / "plugins";
    app::OpenOceanEngine engine(config);
    const auto project_summary = engine.create_project(temp.path / "project", "typed").value();

    const auto asset_id = project::AssetId::generate().value();
    auto asset = asset_fixture(asset_id);
    asset.asset_type = "function_blueprint";
    asset.language.callable.kind = blueprint::CallableKind::kProcedure;
    asset.language.callable.signature_id = "typed.function";
    asset.language.callable.version = 1;
    auto created = engine.create_blueprint_asset(project_summary.project_id, asset,
                                                 "Assets/Blueprints/typed.oobp.json", "studio", 0);
    const auto create_message = created.ok() ? std::string{} : created.status().message();
    INFO(create_message);
    REQUIRE(created.ok());

    auto loaded = engine.get_blueprint_asset(project_summary.project_id, asset_id);
    REQUIRE(loaded.ok());
    CHECK(loaded.value().asset_id == asset_id);
    CHECK(loaded.value().language.callable.signature_id == "typed.function");
    REQUIRE(loaded.value().document.graph.nodes.size() == 3);
    CHECK(std::count_if(loaded.value().document.graph.nodes.begin(),
                        loaded.value().document.graph.nodes.end(), [](const auto& node) {
              return node.language.kind == blueprint::LanguageNodeKind::kEntry;
          }) == 1);
    CHECK(std::count_if(loaded.value().document.graph.nodes.begin(),
                        loaded.value().document.graph.nodes.end(), [](const auto& node) {
              return node.language.kind == blueprint::LanguageNodeKind::kReturn;
          }) == 1);

    REQUIRE(engine
                .rename_blueprint_asset(project_summary.project_id, asset_id, "Renamed Function",
                                        "Assets/Blueprints/renamed.oobp.json", "studio", 0)
                .ok());
    loaded = engine.get_blueprint_asset(project_summary.project_id, asset_id);
    REQUIRE(loaded.ok());
    CHECK(loaded.value().display_name == "Renamed Function");
    REQUIRE(engine
                .rename_blueprint_asset(project_summary.project_id, asset_id, "Stale Rename",
                                        "Assets/Blueprints/stale.oobp.json", "studio", 99)
                .is_error());
    loaded = engine.get_blueprint_asset(project_summary.project_id, asset_id);
    REQUIRE(loaded.ok());
    CHECK(loaded.value().display_name == "Renamed Function");

    auto language = loaded.value().language;
    language.callable.version = 2;
    REQUIRE(engine
                .update_blueprint_language_contract(project_summary.project_id, asset_id, language,
                                                    "studio", 0)
                .ok());
    loaded = engine.get_blueprint_asset(project_summary.project_id, asset_id);
    REQUIRE(loaded.ok());
    CHECK(loaded.value().language.callable.version == 2);
    auto templates = engine.list_blueprint_node_templates(project_summary.project_id);
    REQUIRE(templates.ok());
    const auto call_template =
        std::find_if(templates.value().begin(), templates.value().end(),
                     [&](const auto& item) { return item.target_asset_id == asset_id.value(); });
    REQUIRE(call_template != templates.value().end());
    CHECK(call_template->language_node_kind == "call");
    CHECK(call_template->activation_mode == "exec_action");
    CHECK(std::count_if(call_template->sockets.begin(), call_template->sockets.end(),
                        [](const auto& socket) { return socket.socket_kind == "exec"; }) == 3);
    const auto failed_socket = std::find_if(
        call_template->sockets.begin(), call_template->sockets.end(),
        [](const auto& socket) { return socket.pin_id == "failed"; });
    REQUIRE(failed_socket != call_template->sockets.end());
    CHECK_FALSE(failed_socket->terminal_allowed);
    CHECK(failed_socket->default_route == "graph_failed");

    language = loaded.value().language;
    language.callable.kind = blueprint::CallableKind::kPureFunction;
    language.callable.version = 3;
    language.callable.parameters.push_back(
        {.id = "value",
         .direction = blueprint::FunctionParameterDirection::kInput,
         .schema_id = "BuiltinValue",
         .type_id = "builtin.value",
         .required = true,
         .default_value = std::nullopt});
    REQUIRE(engine
                .update_blueprint_language_contract(project_summary.project_id, asset_id, language,
                                                    "studio", 0)
                .ok());
    loaded = engine.get_blueprint_asset(project_summary.project_id, asset_id);
    REQUIRE(loaded.ok());
    const auto entry = std::find_if(loaded.value().document.graph.nodes.begin(),
                                    loaded.value().document.graph.nodes.end(), [](const auto& node) {
                                        return node.language.kind ==
                                               blueprint::LanguageNodeKind::kEntry;
                                    });
    REQUIRE(entry != loaded.value().document.graph.nodes.end());
    REQUIRE(entry->outputs.size() == 1);
    CHECK(entry->outputs.front().id == "value");
    templates = engine.list_blueprint_node_templates(project_summary.project_id);
    REQUIRE(templates.ok());
    const auto pure_template =
        std::find_if(templates.value().begin(), templates.value().end(),
                     [&](const auto& item) { return item.target_asset_id == asset_id.value(); });
    REQUIRE(pure_template != templates.value().end());
    CHECK(pure_template->activation_mode == "pure_data");
    CHECK(std::none_of(pure_template->sockets.begin(), pure_template->sockets.end(),
                       [](const auto& socket) { return socket.socket_kind == "exec"; }));

    REQUIRE(engine.delete_blueprint_asset(project_summary.project_id, asset_id, "studio", 0).ok());
    REQUIRE(engine.get_blueprint_asset(project_summary.project_id, asset_id).is_error());
    auto assets = engine.list_blueprint_assets(project_summary.project_id, true);
    REQUIRE(assets.ok());
    REQUIRE(assets.value().size() == 1);
    CHECK(assets.value().front().deleted);

    REQUIRE(engine.restore_blueprint_asset(project_summary.project_id, asset_id, "studio").ok());
    loaded = engine.get_blueprint_asset(project_summary.project_id, asset_id);
    REQUIRE(loaded.ok());
    CHECK(loaded.value().asset_id == asset_id);
    REQUIRE(engine.project_history(project_summary.project_id).value().size() == 6);
}

TEST_CASE("project function templates create typed language call nodes",
          "[unit][app][project][language][authoring]") {
    TempRoot temp;
    app::EngineConfig config;
    config.workspace_root = temp.path / "workspace";
    config.plugin_store_root = temp.path / "plugins";
    app::OpenOceanEngine engine(config);
    const auto project_summary = engine.create_project(temp.path / "project", "calls").value();

    const auto function_id = project::AssetId::generate().value();
    auto function = asset_fixture(function_id);
    function.asset_type = "function_blueprint";
    function.display_name = "Normalize";
    function.language.callable.kind = blueprint::CallableKind::kPureFunction;
    function.language.callable.signature_id = "calls.normalize";
    function.language.callable.parameters.push_back(
        {.id = "input",
         .direction = blueprint::FunctionParameterDirection::kInput,
         .schema_id = "BuiltinValue",
         .type_id = "builtin.value",
         .required = true,
         .default_value = std::nullopt});
    REQUIRE(engine
                .create_blueprint_asset(project_summary.project_id, function,
                                        "Assets/Blueprints/normalize.oobp.json", "studio", 0)
                .ok());

    const auto workflow_id = project::AssetId::generate().value();
    auto workflow = asset_fixture(workflow_id);
    workflow.display_name = "Main";
    REQUIRE(engine
                .create_blueprint_asset(project_summary.project_id, workflow,
                                        "Assets/Blueprints/main.oobp.json", "studio", 1)
                .ok());
    REQUIRE(engine.create_session("project-call").ok());
    REQUIRE(engine
                .bind_session_to_asset("project-call", project_summary.project_id, workflow_id)
                .ok());

    app::CreateNodeFromTemplateRequest request;
    request.session_id = "project-call";
    request.template_reference = app::NodeTemplateReference{
        .plugin_id = "openocean.language",
        .plugin_version = "1",
        .manifest_node_id = "Language.Call",
        .target_asset_id = function_id.value(),
    };
    const auto created = engine.create_node_from_template(request);
    REQUIRE(created.ok());
    const auto* node = created.value().graph.find_node(created.value().created_node_id);
    REQUIRE(node != nullptr);
    CHECK(node->language.kind == blueprint::LanguageNodeKind::kCall);
    CHECK(node->language.target_asset_id == function_id.value());
    CHECK(node->activation_mode == blueprint::NodeActivationMode::kPureData);
    REQUIRE(node->inputs.size() == 1);
    CHECK(node->inputs.front().id == "input");
    CHECK(std::none_of(node->inputs.begin(), node->inputs.end(), [](const auto& pin) {
        return pin.kind == blueprint::PinKind::kExec;
    }));

    auto updated_function = engine.get_blueprint_asset(project_summary.project_id, function_id).value();
    auto language = updated_function.language;
    language.callable.version = 2;
    language.callable.parameters.push_back(
        {.id = "scale",
         .direction = blueprint::FunctionParameterDirection::kInput,
         .schema_id = "BuiltinValue",
         .type_id = "builtin.value",
         .required = false,
         .default_value = nlohmann::json(1.0)});
    const auto migrated = engine.update_blueprint_language_contract(
        project_summary.project_id, function_id, language, "studio");
    INFO((migrated.ok() ? std::string{} : migrated.status().message()));
    REQUIRE(migrated.ok());
    auto migrated_caller =
        engine.get_blueprint_asset(project_summary.project_id, workflow_id).value();
    const auto* migrated_call = migrated_caller.document.graph.find_node(created.value().created_node_id);
    REQUIRE(migrated_call != nullptr);
    const auto migrated_call_id = migrated_call->id;
    REQUIRE(migrated_call->inputs.size() == 2);
    CHECK(migrated_call->find_pin("input") != nullptr);
    CHECK(migrated_call->find_pin("scale") != nullptr);
    CHECK(std::any_of(migrated_caller.dependencies.begin(), migrated_caller.dependencies.end(),
                      [&](const auto& dependency) { return dependency.asset_id == function_id; }));

    auto source = *migrated_caller.document.graph.find_node("value");
    blueprint::Pin source_pin;
    source_pin.id = "value";
    source_pin.display_name = "value";
    source_pin.direction = blueprint::PinDirection::kOutput;
    source_pin.kind = blueprint::PinKind::kData;
    source_pin.schema_id = "BuiltinValue";
    source_pin.type_id = "builtin.value";
    source.outputs.push_back(source_pin);
    blueprint::Edge connected;
    connected.id = "edge-value-to-call";
    connected.from_node_id = source.id;
    connected.from_pin_id = source_pin.id;
    connected.to_node_id = migrated_call_id;
    connected.to_pin_id = "input";
    *migrated_caller.document.graph.find_node("value") = std::move(source);
    REQUIRE(migrated_caller.document.graph.add_edge(std::move(connected)));
    REQUIRE(migrated_caller.document.refresh_content_digest().ok());
    project::BlueprintTransaction connect;
    connect.transaction_id = project::AssetId::generate().value();
    connect.author = "studio";
    project::AssetCommand replace_caller;
    replace_caller.kind = project::AssetCommandKind::kReplaceDocument;
    replace_caller.asset_id = workflow_id;
    replace_caller.asset = std::move(migrated_caller);
    connect.commands.push_back(std::move(replace_caller));
    const auto connect_result =
        engine.apply_blueprint_transaction(project_summary.project_id, std::move(connect));
    const auto transaction_message =
        connect_result.ok() ? std::string{} : connect_result.status().message();
    INFO(transaction_message);
    REQUIRE(connect_result.ok());

    updated_function = engine.get_blueprint_asset(project_summary.project_id, function_id).value();
    language = updated_function.language;
    language.callable.version = 3;
    language.callable.parameters.front().type_id = "string";
    const auto rejected = engine.update_blueprint_language_contract(
        project_summary.project_id, function_id, language, "studio");
    REQUIRE(rejected.is_error());
    CHECK(rejected.status().message().find(workflow_id.value()) != std::string::npos);
    CHECK(rejected.status().message().find(migrated_call_id) != std::string::npos);
    CHECK(rejected.status().message().find("edge-value-to-call") != std::string::npos);
    CHECK(engine.get_blueprint_asset(project_summary.project_id, function_id)
              .value()
              .language.callable.parameters.front()
              .type_id == "builtin.value");
}
