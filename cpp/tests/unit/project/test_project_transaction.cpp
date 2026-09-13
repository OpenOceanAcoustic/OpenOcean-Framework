#include <catch2/catch_test_macros.hpp>
#include <chrono>
#include <filesystem>
#include <nlohmann/json.hpp>

#include "openocean/project/project_workspace.hpp"

using namespace openocean;
using namespace openocean::project;

namespace {

struct TempRoot {
    TempRoot() {
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        path = std::filesystem::temp_directory_path() /
               ("openocean_project_tx_" + std::to_string(stamp));
    }
    ~TempRoot() {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
    }
    std::filesystem::path path;
};

AssetId id(std::string_view value) { return AssetId::parse(value).value(); }

BlueprintAsset asset_fixture() {
    blueprint::Graph graph;
    graph.id = "transaction.graph";
    blueprint::Node node;
    node.id = "value";
    node.manifest_node_id = "Builtin.Value.Number";
    REQUIRE(graph.add_node(std::move(node)));
    BlueprintAsset asset;
    asset.asset_id = id("22222222-2222-4222-8222-222222222222");
    asset.display_name = "Main";
    asset.document = blueprint::BlueprintDocument::from_graph(std::move(graph)).value();
    return asset;
}

ProjectStore create_store(const std::filesystem::path& root) {
    return ProjectStore::create(ProjectCreateOptions{
                                    .root = root,
                                    .name = "transactions",
                                    .asset_id_generator =
                                        [] {
                                            return Result<AssetId>::Ok(
                                                id("11111111-1111-4111-8111-111111111111"));
                                        },
                                })
        .value();
}

BlueprintTransaction payload_transaction(std::uint64_t expected_sequence, int value) {
    BlueprintTransaction transaction;
    transaction.transaction_id = id("33333333-3333-4333-8333-333333333333");
    transaction.author = "tester";
    transaction.expected_sequence = expected_sequence;
    AssetCommand command;
    command.kind = AssetCommandKind::kApplyGraphPatch;
    command.asset_id = id("22222222-2222-4222-8222-222222222222");
    command.expected_revision = 0;
    blueprint::GraphPatchOperation payload;
    payload.kind = blueprint::GraphPatchKind::kSetNodePayloadJson;
    payload.node_id = "value";
    payload.payload_json = nlohmann::json{{"value", value}}.dump();
    command.patch.expected_revision = 0;
    command.patch.operations.push_back(std::move(payload));
    transaction.commands.push_back(std::move(command));
    return transaction;
}

}  // namespace

TEST_CASE("ProjectWorkspace persists transaction history and cross-restart undo redo",
          "[unit][project][transaction][journal]") {
    TempRoot temp;
    {
        auto store = create_store(temp.path);
        REQUIRE(store.write_asset(asset_fixture(), "Assets/Blueprints/main.oobp.json").ok());
        auto workspace = ProjectWorkspace::open(std::move(store));
        REQUIRE(workspace.ok());
        auto applied = workspace.value().apply(payload_transaction(0, 9));
        REQUIRE(applied.ok());
        REQUIRE(applied.value().sequence == 1);
        REQUIRE(workspace.value()
                    .load_working_asset(id("22222222-2222-4222-8222-222222222222"))
                    .value()
                    .document.node_payloads.at("value")
                    .at("value") == 9);

        auto undone = workspace.value().undo("tester");
        REQUIRE(undone.ok());
        REQUIRE(undone.value().sequence == 2);
        REQUIRE(workspace.value()
                    .load_working_asset(id("22222222-2222-4222-8222-222222222222"))
                    .value()
                    .document.node_payloads.empty());

        auto redone = workspace.value().redo("tester");
        REQUIRE(redone.ok());
        REQUIRE(redone.value().sequence == 3);
        REQUIRE(workspace.value().history().size() == 3);
    }

    auto reopened_store = ProjectStore::open(temp.path, ProjectOpenMode::kReadWrite);
    REQUIRE(reopened_store.ok());
    auto reopened = ProjectWorkspace::open(std::move(reopened_store).value());
    REQUIRE(reopened.ok());
    REQUIRE(reopened.value().history().size() == 3);
    REQUIRE(reopened.value()
                .load_working_asset(id("22222222-2222-4222-8222-222222222222"))
                .value()
                .document.node_payloads.at("value")
                .at("value") == 9);
}

TEST_CASE("ProjectWorkspace rejects stale and partially invalid transactions atomically",
          "[unit][project][transaction][atomic]") {
    TempRoot temp;
    auto store = create_store(temp.path);
    REQUIRE(store.write_asset(asset_fixture(), "Assets/Blueprints/main.oobp.json").ok());
    auto workspace = ProjectWorkspace::open(std::move(store)).value();

    auto stale = payload_transaction(7, 9);
    REQUIRE(workspace.apply(std::move(stale)).is_error());
    REQUIRE(workspace.sequence() == 0);

    auto transaction = payload_transaction(0, 9);
    AssetCommand invalid;
    invalid.kind = AssetCommandKind::kRename;
    invalid.asset_id = id("44444444-4444-4444-8444-444444444444");
    invalid.relative_path = "Assets/Blueprints/missing.oobp.json";
    transaction.commands.push_back(std::move(invalid));
    REQUIRE(workspace.apply(std::move(transaction)).is_error());
    REQUIRE(workspace.sequence() == 0);
    REQUIRE(workspace.history().empty());
    REQUIRE(workspace.load_working_asset(id("22222222-2222-4222-8222-222222222222"))
                .value()
                .document.node_payloads.empty());
}

TEST_CASE("Project semantic validation rejects edits and undo before writing the journal",
          "[unit][project][transaction]") {
    TempRoot temp;
    auto store = create_store(temp.path);
    REQUIRE(store.write_asset(asset_fixture(), "Assets/Blueprints/main.oobp.json").ok());
    auto workspace = ProjectWorkspace::open(std::move(store)).value();
    bool reject_empty = false;
    workspace.set_asset_validator([&](const BlueprintAsset& asset) {
        if ((reject_empty && asset.document.node_payloads.empty()) ||
            (!asset.document.node_payloads.empty() &&
             asset.document.node_payloads.at("value").at("value") == 13))
            return Status::Error(ErrorCode::kSchemaViolation,
                                 "domain validator rejected candidate");
        return Status::Ok();
    });
    REQUIRE_FALSE(workspace.apply(payload_transaction(0, 13)).ok());
    REQUIRE(workspace.sequence() == 0);
    REQUIRE(workspace.history().empty());
    REQUIRE(workspace.load_working_asset(asset_fixture().asset_id)
                .value()
                .document.node_payloads.empty());
    REQUIRE(workspace.apply(payload_transaction(0, 9)).ok());
    reject_empty = true;
    REQUIRE_FALSE(workspace.undo("tester").ok());
    REQUIRE(workspace.sequence() == 1);
    REQUIRE(workspace.history().size() == 1);
    REQUIRE(workspace.load_working_asset(asset_fixture().asset_id)
                .value()
                .document.node_payloads.at("value")
                .at("value") == 9);
    reject_empty = false;
    REQUIRE(workspace.undo("tester").ok());
    REQUIRE(workspace.redo("tester").ok());
}

TEST_CASE("ProjectWorkspace registry snapshots include unsaved journal assets and undo",
          "[project][registry][transaction]") {
    TempRoot temp;
    auto workspace = ProjectWorkspace::open(create_store(temp.path)).value();
    const auto asset = asset_fixture();
    BlueprintTransaction transaction;
    transaction.transaction_id = AssetId::generate().value();
    transaction.author = "test";
    AssetCommand create;
    create.kind = AssetCommandKind::kCreate;
    create.asset_id = asset.asset_id;
    create.asset = asset;
    create.relative_path = "Assets/Blueprints/new.oobp.json";
    transaction.commands.push_back(create);
    REQUIRE(workspace.apply(std::move(transaction)).ok());
    REQUIRE(workspace.store().registry().find(asset.asset_id) == nullptr);
    auto frozen = workspace.working_registry().value();
    REQUIRE(frozen.find(asset.asset_id) != nullptr);
    REQUIRE(frozen.find(asset.asset_id)->document_digest == asset.document.content_digest);
    REQUIRE(workspace.undo("test").ok());
    REQUIRE(workspace.working_registry().value().find(asset.asset_id) == nullptr);
    REQUIRE(frozen.find(asset.asset_id) != nullptr);
    REQUIRE(workspace.redo("test").ok());
    REQUIRE(workspace.working_registry().value().find(asset.asset_id) != nullptr);
}
