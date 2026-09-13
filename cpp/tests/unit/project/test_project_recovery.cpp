#include <catch2/catch_test_macros.hpp>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <nlohmann/json.hpp>

#include "openocean/project/project_workspace.hpp"

using namespace openocean;
using namespace openocean::project;

namespace {

struct TempRoot {
    TempRoot() {
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        path = std::filesystem::temp_directory_path() /
               ("openocean_project_recovery_" + std::to_string(stamp));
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
    graph.id = "recovery.graph";
    blueprint::Node node;
    node.id = "value";
    node.manifest_node_id = "Builtin.Value.Number";
    REQUIRE(graph.add_node(std::move(node)));
    BlueprintAsset asset;
    asset.asset_id = id("22222222-2222-4222-8222-222222222222");
    asset.display_name = "Recovery";
    asset.document = blueprint::BlueprintDocument::from_graph(std::move(graph)).value();
    return asset;
}

ProjectWorkspace workspace_fixture(const std::filesystem::path& root) {
    auto store =
        ProjectStore::create(
            ProjectCreateOptions{
                .root = root,
                .name = "recovery",
                .asset_id_generator =
                    [] { return Result<AssetId>::Ok(id("11111111-1111-4111-8111-111111111111")); },
            })
            .value();
    REQUIRE(store.write_asset(asset_fixture(), "Assets/Blueprints/main.oobp.json").ok());
    return ProjectWorkspace::open(std::move(store)).value();
}

TransactionResult set_value(ProjectWorkspace& workspace, int value,
                            std::string_view transaction_id) {
    const auto asset_id = id("22222222-2222-4222-8222-222222222222");
    BlueprintTransaction transaction;
    transaction.transaction_id = id(transaction_id);
    transaction.author = "tester";
    transaction.expected_sequence = workspace.sequence();
    AssetCommand command;
    command.kind = AssetCommandKind::kApplyGraphPatch;
    command.asset_id = asset_id;
    command.expected_revision = workspace.load_working_asset(asset_id).value().document.revision;
    blueprint::GraphPatchOperation payload;
    payload.kind = blueprint::GraphPatchKind::kSetNodePayloadJson;
    payload.node_id = "value";
    payload.payload_json = nlohmann::json{{"value", value}}.dump();
    command.patch.operations.push_back(std::move(payload));
    transaction.commands.push_back(std::move(command));
    return workspace.apply(std::move(transaction)).value();
}

}  // namespace

TEST_CASE("ProjectWorkspace autosave never overwrites canonical asset and checkpoint is explicit",
          "[unit][project][autosave][checkpoint]") {
    TempRoot temp;
    auto workspace = workspace_fixture(temp.path);
    const auto asset_id = id("22222222-2222-4222-8222-222222222222");
    set_value(workspace, 9, "33333333-3333-4333-8333-333333333333");

    auto canonical = workspace.store().load_asset(asset_id).value();
    REQUIRE(canonical.document.node_payloads.empty());
    auto autosave = workspace.autosave(asset_id);
    REQUIRE(autosave.ok());
    REQUIRE(std::filesystem::exists(autosave.value().path));
    REQUIRE(workspace.recovery_candidates().value().size() == 1);
    REQUIRE(workspace.store().load_asset(asset_id).value().document.node_payloads.empty());

    REQUIRE(workspace.save_checkpoint().ok());
    REQUIRE(workspace.store().load_asset(asset_id).value().document.node_payloads.at("value").at(
                "value") == 9);
    REQUIRE(workspace.recovery_candidates().value().empty());
}

TEST_CASE("ProjectWorkspace recovery appends history and restores selected autosave",
          "[unit][project][autosave][recovery]") {
    TempRoot temp;
    auto workspace = workspace_fixture(temp.path);
    const auto asset_id = id("22222222-2222-4222-8222-222222222222");
    set_value(workspace, 4, "33333333-3333-4333-8333-333333333333");
    auto saved = workspace.autosave(asset_id).value();
    set_value(workspace, 8, "44444444-4444-4444-8444-444444444444");

    const auto before_sequence = workspace.sequence();
    auto recovered = workspace.recover(saved.candidate_id, "tester");
    REQUIRE(recovered.ok());
    REQUIRE(recovered.value().sequence == before_sequence + 1);
    REQUIRE(workspace.load_working_asset(asset_id).value().document.node_payloads.at("value").at(
                "value") == 4);
    REQUIRE(workspace.history().back().relation == TransactionRelation::kRecovery);
    REQUIRE(workspace.discard_recovery_candidate(saved.candidate_id).ok());
    REQUIRE(workspace.recovery_candidates().value().empty());
}

TEST_CASE("ProjectWorkspace rolls back prepared journal and rejects committed tampering",
          "[unit][project][journal][corrupt]") {
    TempRoot temp;
    {
        auto workspace = workspace_fixture(temp.path);
        const auto prepared =
            temp.path / ".openocean/journal" /
            "00000000000000000001-33333333-3333-4333-8333-333333333333.ootxn.json";
        std::ofstream(prepared)
            << R"({"format":"openocean.blueprint_transaction","format_version":1,"state":"prepared"})";
    }
    {
        auto store = ProjectStore::open(temp.path, ProjectOpenMode::kReadWrite);
        REQUIRE(store.ok());
        auto recovered = ProjectWorkspace::open(std::move(store).value());
        const auto recovery_message =
            recovered.is_error() ? recovered.status().message() : std::string("ok");
        INFO(recovery_message);
        REQUIRE(recovered.ok());
        REQUIRE(recovered.value().sequence() == 0);
        REQUIRE(std::filesystem::exists(
            temp.path / ".openocean/journal" /
            "00000000000000000001-33333333-3333-4333-8333-333333333333.ootxn.json.aborted"));
        set_value(recovered.value(), 2, "44444444-4444-4444-8444-444444444444");
    }

    const auto committed = temp.path / ".openocean/journal" /
                           "00000000000000000001-44444444-4444-4444-8444-444444444444.ootxn.json";
    auto text = nlohmann::json::parse([&] {
        std::ifstream input(committed);
        return std::string(std::istreambuf_iterator<char>(input), {});
    }());
    text["author"] = "tampered";
    std::ofstream(committed, std::ios::trunc) << text.dump();

    auto store = ProjectStore::open(temp.path, ProjectOpenMode::kReadWrite);
    REQUIRE(store.ok());
    REQUIRE(ProjectWorkspace::open(std::move(store).value()).is_error());
}
