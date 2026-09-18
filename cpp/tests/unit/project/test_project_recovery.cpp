#include <catch2/catch_test_macros.hpp>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <nlohmann/json.hpp>

#include "openocean/cache/fingerprint.hpp"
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

nlohmann::json read_json(const std::filesystem::path& path) {
    std::ifstream input(path);
    REQUIRE(input.good());
    nlohmann::json value;
    input >> value;
    return value;
}

std::string recovery_hash(const nlohmann::json& value) {
    cache::FingerprintBuilder builder;
    REQUIRE(builder.feed_json("project_recovery_storage", value).ok());
    const auto digest = builder.finalize_checked();
    REQUIRE(digest.ok());
    return digest.value().to_hex();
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

TEST_CASE("Recovery checkpoint anchors replay while undo bodies remain lazy",
          "[project][performance]") {
    TempRoot root;
    {
        auto workspace = workspace_fixture(root.path);
        set_value(workspace, 1, "33333333-3333-4333-8333-333333333333");
        REQUIRE(workspace.save_checkpoint().ok());
        REQUIRE(std::filesystem::is_regular_file(root.path / ".openocean/checkpoints/latest.json"));
        set_value(workspace, 2, "44444444-4444-4444-8444-444444444444");
    }
    auto store = ProjectStore::open(root.path, ProjectOpenMode::kReadWrite);
    REQUIRE(store.ok());
    REQUIRE(store.value().manifest().format_version == 2);
    auto reopened = ProjectWorkspace::open(std::move(store).value());
    REQUIRE(reopened.ok());
    REQUIRE(reopened.value().undo("recovery").ok());
    REQUIRE(reopened.value().undo("across-checkpoint").ok());
    REQUIRE(reopened.value().redo("across-checkpoint").ok());
}

TEST_CASE("Damaged latest checkpoint falls back and replays committed tail without losing undo",
          "[project][performance][recovery]") {
    TempRoot root;
    {
        auto workspace = workspace_fixture(root.path);
        set_value(workspace, 1, "33333333-3333-4333-8333-333333333333");
        REQUIRE(workspace.save_checkpoint().ok());
        set_value(workspace, 2, "44444444-4444-4444-8444-444444444444");
        REQUIRE(workspace.save_checkpoint().ok());
    }
    const auto directory = root.path / ".openocean/checkpoints";
    nlohmann::json pointer;
    {
        std::ifstream source(directory / "latest.json");
        source >> pointer;
    }
    const auto damaged = directory / (pointer.at("digest").get<std::string>() + ".checkpoint.json");
    std::ofstream(damaged, std::ios::trunc) << "truncated";
    auto store = ProjectStore::open(root.path, ProjectOpenMode::kReadWrite);
    REQUIRE(store.ok());
    auto reopened = ProjectWorkspace::open(std::move(store).value());
    INFO((reopened.ok() ? "ok" : reopened.status().message()));
    REQUIRE(reopened.ok());
    REQUIRE(reopened.value().sequence() == 2);
    REQUIRE(reopened.value().undo("tail").ok());
    REQUIRE(reopened.value().undo("before-checkpoint").ok());
    REQUIRE(std::filesystem::exists(damaged));
}

TEST_CASE("Workspace validates checkpoint assets without requiring damaged canonical copies",
          "[project][performance][recovery]") {
    TempRoot root;
    {
        auto workspace = workspace_fixture(root.path);
        set_value(workspace, 7, "33333333-3333-4333-8333-333333333333");
        REQUIRE(workspace.save_checkpoint().ok());
    }
    std::ofstream(root.path / "Assets/Blueprints/main.oobp.json", std::ios::trunc) << "truncated";
    // Direct store access still verifies canonical files; only the workspace
    // recovery entry point can select a separately verified snapshot.
    REQUIRE(ProjectStore::open(root.path, ProjectOpenMode::kReadOnly).is_error());
    auto reopened = ProjectWorkspace::open(root.path, ProjectOpenMode::kReadWrite);
    REQUIRE(reopened.ok());
    const auto asset = reopened.value().load_working_asset(asset_fixture().asset_id);
    REQUIRE(asset.ok());
    REQUIRE(asset.value().document.node_payloads.at("value").at("value") == 7);
    REQUIRE(reopened.value().undo("checkpoint recovery").ok());
}

TEST_CASE("Checkpoint v3 publishes only new history in linked immutable segments",
          "[project][performance][checkpoint-segments]") {
    TempRoot root;
    std::string first_segment_digest;
    constexpr int final_sequence = 34;
    {
        auto workspace = workspace_fixture(root.path);
        set_value(workspace, 1, "33333333-3333-4333-8333-333333333333");
        REQUIRE(workspace.save_checkpoint().ok());
        const auto directory = root.path / ".openocean/checkpoints";
        const auto first_pointer = read_json(directory / "latest.json");
        REQUIRE(first_pointer.at("format_version") == 3);
        const auto first_anchor = read_json(
            directory / (first_pointer.at("digest").get<std::string>() + ".checkpoint.json"));
        REQUIRE(first_anchor.at("format_version") == 3);
        REQUIRE_FALSE(first_anchor.contains("history"));
        REQUIRE_FALSE(first_anchor.contains("assets"));
        first_segment_digest = first_anchor.at("history_segment_digest").get<std::string>();
        const auto first_segment = read_json(directory / (first_segment_digest + ".history.json"));
        REQUIRE(first_segment.at("history").size() == 1);
        REQUIRE(first_segment.at("base_sequence") == 0);
        REQUIRE(first_segment.at("sequence") == 1);

        set_value(workspace, 2, "44444444-4444-4444-8444-444444444444");
        REQUIRE(workspace.save_checkpoint().ok());
        const auto second_pointer = read_json(directory / "latest.json");
        const auto second_anchor = read_json(
            directory / (second_pointer.at("digest").get<std::string>() + ".checkpoint.json"));
        REQUIRE(second_anchor.dump().size() < 512);
        const auto second_segment =
            read_json(directory / (second_anchor.at("history_segment_digest").get<std::string>() +
                                   ".history.json"));
        REQUIRE(second_segment.at("history").size() == 1);
        REQUIRE_FALSE(second_segment.contains("undo"));
        REQUIRE_FALSE(second_segment.contains("redo"));
        REQUIRE_FALSE(second_segment.contains("purged"));
        REQUIRE(second_segment.at("base_sequence") == 1);
        REQUIRE(second_segment.at("sequence") == 2);
        REQUIRE(second_segment.at("previous_segment_digest") == first_segment_digest);

        auto previous_segment_digest =
            second_anchor.at("history_segment_digest").get<std::string>();
        for (int value = 3; value <= final_sequence; ++value) {
            auto transaction_id = AssetId::generate();
            REQUIRE(transaction_id.ok());
            set_value(workspace, value, transaction_id.value().value());
            REQUIRE(workspace.save_checkpoint().ok());
            const auto pointer = read_json(directory / "latest.json");
            const auto anchor = read_json(
                directory / (pointer.at("digest").get<std::string>() + ".checkpoint.json"));
            CHECK(anchor.dump().size() < 512);
            const auto segment_digest = anchor.at("history_segment_digest").get<std::string>();
            const auto segment = read_json(directory / (segment_digest + ".history.json"));
            CHECK(segment.at("history").size() == 1);
            CHECK(segment.at("base_sequence") == value - 1);
            CHECK(segment.at("sequence") == value);
            CHECK(segment.at("previous_segment_digest") == previous_segment_digest);
            previous_segment_digest = segment_digest;
        }
    }

    // A valid v3 anchor must not read journal bodies at or before its sequence.
    const auto old_journal = root.path / ".openocean/journal" /
                             "00000000000000000001-33333333-3333-4333-8333-333333333333.ootxn.json";
    std::ofstream(old_journal, std::ios::trunc) << "damaged old journal";
    auto reopened = ProjectWorkspace::open(root.path, ProjectOpenMode::kReadWrite);
    REQUIRE(reopened.ok());
    REQUIRE(reopened.value().sequence() == final_sequence);
    REQUIRE(reopened.value().history().size() == final_sequence);
    REQUIRE(reopened.value().undo("segment recovery").ok());
}

TEST_CASE("Checkpoint v3 roundtrips tombstones, transaction hashes and reconstructed undo",
          "[project][performance][checkpoint-segments][tombstone]") {
    TempRoot root;
    const auto asset_id = asset_fixture().asset_id;
    std::string transaction_hash;
    {
        auto workspace = workspace_fixture(root.path);
        BlueprintTransaction transaction;
        transaction.transaction_id = id("33333333-3333-4333-8333-333333333333");
        transaction.author = "tester";
        transaction.expected_sequence = 0;
        AssetCommand remove;
        remove.kind = AssetCommandKind::kDelete;
        remove.asset_id = asset_id;
        transaction.commands.push_back(std::move(remove));
        const auto removed = workspace.apply(std::move(transaction));
        REQUIRE(removed.ok());
        transaction_hash = removed.value().record_hash;
        REQUIRE(workspace.save_checkpoint().ok());
        const auto directory = root.path / ".openocean/checkpoints";
        const auto pointer = read_json(directory / "latest.json");
        const auto anchor =
            read_json(directory / (pointer.at("digest").get<std::string>() + ".checkpoint.json"));
        REQUIRE(anchor.at("transaction_hash") == transaction_hash);
    }
    auto reopened = ProjectWorkspace::open(root.path, ProjectOpenMode::kReadWrite);
    REQUIRE(reopened.ok());
    REQUIRE(reopened.value().sequence() == 1);
    REQUIRE(reopened.value().history().size() == 1);
    REQUIRE(reopened.value().history().front().record_hash == transaction_hash);
    const auto assets = reopened.value().list_working_assets(true);
    REQUIRE(assets.size() == 1);
    REQUIRE(assets.front().asset_id == asset_id);
    REQUIRE(assets.front().deleted);
    REQUIRE_FALSE(assets.front().content_digest.empty());
    REQUIRE(reopened.value().undo("restore tombstone").ok());
    REQUIRE(reopened.value().load_working_asset(asset_id).ok());
}

TEST_CASE("Workspace fails explicitly when no checkpoint anchor remains valid",
          "[project][performance][checkpoint-segments][recovery]") {
    TempRoot root;
    {
        auto workspace = workspace_fixture(root.path);
        set_value(workspace, 1, "33333333-3333-4333-8333-333333333333");
        REQUIRE(workspace.save_checkpoint().ok());
    }
    const auto directory = root.path / ".openocean/checkpoints";
    const auto pointer = read_json(directory / "latest.json");
    const auto anchor = directory / (pointer.at("digest").get<std::string>() + ".checkpoint.json");
    std::ofstream(anchor, std::ios::trunc) << "damaged only checkpoint";
    const auto reopened = ProjectWorkspace::open(root.path, ProjectOpenMode::kReadWrite);
    REQUIRE_FALSE(reopened.ok());
    REQUIRE(reopened.status().code() == ErrorCode::kCacheCorrupt);
    REQUIRE(std::filesystem::exists(anchor));
}

TEST_CASE("Legacy v2 checkpoint is readable and migrates to a self-contained v3 segment",
          "[project][performance][checkpoint-segments][compatibility]") {
    TempRoot root;
    const auto transaction_id = "33333333-3333-4333-8333-333333333333";
    {
        auto workspace = workspace_fixture(root.path);
        set_value(workspace, 1, transaction_id);
        REQUIRE(workspace.save_checkpoint().ok());
    }
    const auto directory = root.path / ".openocean/checkpoints";
    const auto v3_pointer = read_json(directory / "latest.json");
    const auto v3_anchor =
        read_json(directory / (v3_pointer.at("digest").get<std::string>() + ".checkpoint.json"));
    const auto segment = read_json(
        directory / (v3_anchor.at("history_segment_digest").get<std::string>() + ".history.json"));
    nlohmann::json legacy{{"format", "openocean.project_checkpoint"},
                          {"format_version", 2},
                          {"sequence", segment.at("sequence")},
                          {"transaction_hash", segment.at("transaction_hash")},
                          {"assets", segment.at("assets")},
                          {"history", segment.at("history")},
                          {"undo", nlohmann::json::array({transaction_id})},
                          {"redo", nlohmann::json::array()},
                          {"purged", nlohmann::json::array()}};
    const auto legacy_digest = recovery_hash(legacy);
    std::ofstream(directory / (legacy_digest + ".checkpoint.json")) << legacy.dump();
    std::ofstream(directory / "latest.json")
        << nlohmann::json{{"digest", legacy_digest}, {"format_version", 2}}.dump();

    auto reopened = ProjectWorkspace::open(root.path, ProjectOpenMode::kReadWrite);
    REQUIRE(reopened.ok());
    REQUIRE(reopened.value().sequence() == 1);
    REQUIRE(reopened.value().undo_redo_state().undo_count == 1);
    REQUIRE(reopened.value().save_checkpoint().ok());
    const auto migrated_pointer = read_json(directory / "latest.json");
    REQUIRE(migrated_pointer.at("format_version") == 3);
    const auto migrated_anchor = read_json(
        directory / (migrated_pointer.at("digest").get<std::string>() + ".checkpoint.json"));
    const auto migrated_segment =
        read_json(directory / (migrated_anchor.at("history_segment_digest").get<std::string>() +
                               ".history.json"));
    REQUIRE(migrated_segment.at("base_sequence") == 0);
    REQUIRE(migrated_segment.at("history").size() == 1);
}
