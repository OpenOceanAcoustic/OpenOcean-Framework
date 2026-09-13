#include <catch2/catch_test_macros.hpp>
#include <chrono>
#include <filesystem>

#include "openocean/project/project_workspace.hpp"

using namespace openocean;
using namespace openocean::project;

namespace {

struct TempRoot {
    TempRoot() {
        path = std::filesystem::temp_directory_path() /
               ("openocean_asset_lifecycle_" +
                std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    }
    ~TempRoot() {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
    }
    std::filesystem::path path;
};

AssetId id(std::string_view value) { return AssetId::parse(value).value(); }

BlueprintAsset asset() {
    blueprint::Graph graph;
    graph.id = "asset.lifecycle";
    BlueprintAsset value;
    value.asset_id = id("22222222-2222-4222-8222-222222222222");
    value.display_name = "Main";
    value.document = blueprint::BlueprintDocument::from_graph(std::move(graph)).value();
    return value;
}

ProjectWorkspace workspace(const std::filesystem::path& root) {
    auto store =
        ProjectStore::create(
            ProjectCreateOptions{
                .root = root,
                .name = "lifecycle",
                .asset_id_generator =
                    [] { return Result<AssetId>::Ok(id("11111111-1111-4111-8111-111111111111")); },
            })
            .value();
    REQUIRE(store.write_asset(asset(), "Assets/Blueprints/main.oobp.json").ok());
    return ProjectWorkspace::open(std::move(store)).value();
}

TransactionResult apply_command(ProjectWorkspace& workspace_value, AssetCommand command,
                                std::string_view transaction_id) {
    BlueprintTransaction transaction;
    transaction.transaction_id = id(transaction_id);
    transaction.author = "tester";
    transaction.expected_sequence = workspace_value.sequence();
    transaction.commands.push_back(std::move(command));
    return workspace_value.apply(std::move(transaction)).value();
}

}  // namespace

TEST_CASE("Project checkpoint materializes rename without changing AssetId",
          "[unit][project][asset][rename]") {
    TempRoot temp;
    auto value = workspace(temp.path);
    const auto asset_id = id("22222222-2222-4222-8222-222222222222");
    AssetCommand rename;
    rename.kind = AssetCommandKind::kRename;
    rename.asset_id = asset_id;
    rename.relative_path = "Assets/Blueprints/renamed.oobp.json";
    rename.display_name = "Renamed";
    apply_command(value, std::move(rename), "33333333-3333-4333-8333-333333333333");

    REQUIRE(value.save_checkpoint().ok());
    REQUIRE_FALSE(std::filesystem::exists(temp.path / "Assets/Blueprints/main.oobp.json"));
    REQUIRE(std::filesystem::exists(temp.path / "Assets/Blueprints/renamed.oobp.json"));
    REQUIRE(value.store().registry().find(asset_id)->relative_path ==
            "Assets/Blueprints/renamed.oobp.json");
    REQUIRE(value.store().load_asset(asset_id).value().display_name == "Renamed");
}

TEST_CASE("Project delete moves asset to trash and restore keeps identity",
          "[unit][project][asset][trash]") {
    TempRoot temp;
    auto value = workspace(temp.path);
    const auto asset_id = id("22222222-2222-4222-8222-222222222222");
    AssetCommand remove;
    remove.kind = AssetCommandKind::kDelete;
    remove.asset_id = asset_id;
    apply_command(value, std::move(remove), "33333333-3333-4333-8333-333333333333");
    REQUIRE(value.save_checkpoint().ok());
    REQUIRE(value.store().load_asset(asset_id).is_error());
    REQUIRE(value.store().registry().find(asset_id)->deleted);
    REQUIRE(std::filesystem::exists(temp.path / ".openocean/trash" / asset_id.value() /
                                    "main.oobp.json"));

    AssetCommand restore;
    restore.kind = AssetCommandKind::kRestore;
    restore.asset_id = asset_id;
    apply_command(value, std::move(restore), "44444444-4444-4444-8444-444444444444");
    REQUIRE(value.save_checkpoint().ok());
    REQUIRE(value.store().load_asset(asset_id).ok());
    REQUIRE_FALSE(value.store().registry().find(asset_id)->deleted);
    REQUIRE(value.store().load_asset(asset_id).value().asset_id == asset_id);
}

TEST_CASE("Emptying project trash is explicit, durable, and cannot be undone",
          "[unit][project][asset][trash][purge]") {
    TempRoot temp;
    const auto asset_id = id("22222222-2222-4222-8222-222222222222");
    {
        auto value = workspace(temp.path);
        AssetCommand remove;
        remove.kind = AssetCommandKind::kDelete;
        remove.asset_id = asset_id;
        apply_command(value, std::move(remove), "33333333-3333-4333-8333-333333333333");
        REQUIRE(value.save_checkpoint().ok());
        REQUIRE(value.empty_trash().value() == 1);
        REQUIRE_FALSE(std::filesystem::exists(temp.path / ".openocean/trash" / asset_id.value()));
        REQUIRE(value.undo("tester").is_error());
    }

    auto store = ProjectStore::open(temp.path, ProjectOpenMode::kReadWrite).value();
    auto reopened = ProjectWorkspace::open(std::move(store)).value();
    REQUIRE(reopened.undo("tester").is_error());
    AssetCommand restore;
    restore.kind = AssetCommandKind::kRestore;
    restore.asset_id = asset_id;
    BlueprintTransaction transaction;
    transaction.transaction_id = id("44444444-4444-4444-8444-444444444444");
    transaction.author = "tester";
    transaction.expected_sequence = reopened.sequence();
    transaction.commands.push_back(std::move(restore));
    REQUIRE(reopened.apply(std::move(transaction)).is_error());
}
