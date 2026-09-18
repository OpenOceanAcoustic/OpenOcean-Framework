#include <catch2/catch_test_macros.hpp>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <sstream>

#include "openocean/project/project_store.hpp"
#include "openocean/resource/atomic_file_writer.hpp"

using namespace openocean;
using namespace openocean::project;

namespace {

struct TempRoot {
    TempRoot() {
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        path = std::filesystem::temp_directory_path() /
               ("openocean_project_store_" + std::to_string(stamp));
    }
    ~TempRoot() {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
    }
    std::filesystem::path path;
};

AssetId fixed_id(std::string_view value) { return AssetId::parse(value).value(); }

blueprint::BlueprintDocument document_fixture(std::string id) {
    blueprint::Graph graph;
    graph.id = std::move(id);
    return blueprint::BlueprintDocument::from_graph(std::move(graph)).value();
}

BlueprintAsset asset_fixture(std::string_view value, std::string display_name) {
    BlueprintAsset asset;
    asset.asset_id = fixed_id(value);
    asset.display_name = std::move(display_name);
    asset.document = document_fixture("project.store.graph");
    return asset;
}

std::string read_text(const std::filesystem::path& path) {
    std::ifstream stream(path, std::ios::binary);
    REQUIRE(stream.is_open());
    std::ostringstream buffer;
    buffer << stream.rdbuf();
    return buffer.str();
}

}  // namespace

TEST_CASE("ProjectStore creates the fixed layout and opens it read-only",
          "[unit][project][store]") {
    TempRoot temp;
    auto created = ProjectStore::create(ProjectCreateOptions{
        .root = temp.path,
        .name = "demo",
        .asset_id_generator =
            [] { return Result<AssetId>::Ok(fixed_id("11111111-1111-4111-8111-111111111111")); },
    });
    REQUIRE(created.ok());
    auto writer = std::move(created).value();
    REQUIRE(writer.mode() == ProjectOpenMode::kReadWrite);
    REQUIRE(writer.manifest().project_id == fixed_id("11111111-1111-4111-8111-111111111111"));
    REQUIRE(std::filesystem::exists(temp.path / "demo.ooproject.json"));
    REQUIRE(std::filesystem::exists(temp.path / "Assets/Blueprints"));
    REQUIRE(std::filesystem::exists(temp.path / ".openocean/registry.json"));
    REQUIRE(std::filesystem::exists(temp.path / ".openocean/journal"));
    REQUIRE(std::filesystem::exists(temp.path / ".openocean/checkpoints"));
    REQUIRE(std::filesystem::exists(temp.path / ".openocean/autosave"));
    REQUIRE(std::filesystem::exists(temp.path / ".openocean/trash"));

    auto second_writer = ProjectStore::open(temp.path, ProjectOpenMode::kReadWrite);
    REQUIRE(second_writer.is_error());
    REQUIRE(second_writer.status().code() == ErrorCode::kPermissionDenied);

    auto reader = ProjectStore::open(temp.path, ProjectOpenMode::kReadOnly);
    REQUIRE(reader.ok());
    REQUIRE(reader.value().mode() == ProjectOpenMode::kReadOnly);
}

TEST_CASE("ProjectStore writes assets atomically inside the project root",
          "[unit][project][store][atomic]") {
    TempRoot temp;
    auto store = ProjectStore::create(ProjectCreateOptions{
                                          .root = temp.path,
                                          .name = "atomic",
                                          .asset_id_generator =
                                              [] {
                                                  return Result<AssetId>::Ok(fixed_id(
                                                      "11111111-1111-4111-8111-111111111111"));
                                              },
                                      })
                     .value();

    auto asset = asset_fixture("22222222-2222-4222-8222-222222222222", "Main");
    REQUIRE(store.write_asset(asset, "Assets/Blueprints/main.oobp.json").ok());
    auto loaded = store.load_asset(asset.asset_id);
    REQUIRE(loaded.ok());
    REQUIRE(loaded.value().display_name == "Main");
    REQUIRE(store.registry().find(asset.asset_id) != nullptr);

    asset.display_name = "Renamed";
    asset.document.revision = 1;
    REQUIRE(asset.document.refresh_content_digest().ok());
    REQUIRE(store.write_asset(asset, "Assets/Blueprints/main.oobp.json").ok());
    REQUIRE(ProjectStore::read_asset_file(temp.path / "Assets/Blueprints/main.oobp.json")
                .value()
                .display_name == "Renamed");
    for (const auto& entry : std::filesystem::directory_iterator(temp.path / "Assets/Blueprints")) {
        REQUIRE(entry.path().filename().string().find(".tmp.") == std::string::npos);
    }

    REQUIRE(store.write_asset(asset, "../escape.oobp.json").is_error());
    REQUIRE(store.write_asset(asset, temp.path.parent_path() / "outside.oobp.json").is_error());
    REQUIRE_FALSE(std::filesystem::exists(temp.path.parent_path() / "outside.oobp.json"));

    REQUIRE(store.write_asset(asset, "Assets/Blueprints/moved.oobp.json").is_error());
    REQUIRE(std::filesystem::exists(temp.path / "Assets/Blueprints/main.oobp.json"));
    REQUIRE_FALSE(std::filesystem::exists(temp.path / "Assets/Blueprints/moved.oobp.json"));
}

TEST_CASE("ProjectStore writer lock records auditable ownership metadata",
          "[unit][project][store][lock]") {
    TempRoot temp;
    {
        auto created = ProjectStore::create(ProjectCreateOptions{
            .root = temp.path,
            .name = "lock",
            .asset_id_generator =
                [] {
                    return Result<AssetId>::Ok(fixed_id("11111111-1111-4111-8111-111111111111"));
                },
        });
        REQUIRE(created.ok());
    }
    const auto metadata = read_text(temp.path / ".openocean/project.lock");
    REQUIRE(metadata.find("pid=") != std::string::npos);
    REQUIRE(metadata.find("host=") != std::string::npos);
    REQUIRE(metadata.find("started_utc=") != std::string::npos);
}

TEST_CASE("ProjectStore rebuilds registry from canonical blueprint assets",
          "[unit][project][store][rebuild]") {
    TempRoot temp;
    auto store = ProjectStore::create(ProjectCreateOptions{
                                          .root = temp.path,
                                          .name = "rebuild",
                                          .asset_id_generator =
                                              [] {
                                                  return Result<AssetId>::Ok(fixed_id(
                                                      "11111111-1111-4111-8111-111111111111"));
                                              },
                                      })
                     .value();
    auto first = asset_fixture("22222222-2222-4222-8222-222222222222", "First");
    REQUIRE(store.write_asset(first, "Assets/Blueprints/first.oobp.json").ok());

    std::filesystem::remove(temp.path / ".openocean/registry.json");
    REQUIRE(store.rebuild_registry().ok());
    REQUIRE(store.registry().entries().size() == 1);
    REQUIRE(std::filesystem::exists(temp.path / ".openocean/registry.json"));

    auto duplicate = first;
    duplicate.display_name = "Duplicate";
    const auto duplicate_path = temp.path / "Assets/Blueprints/duplicate.oobp.json";
    openocean::resource::AtomicFileWriter writer(duplicate_path.string());
    REQUIRE(writer.open().ok());
    const auto duplicate_json = duplicate.to_json();
    REQUIRE(writer.write(duplicate_json.data(), duplicate_json.size()).ok());
    REQUIRE(writer.commit().ok());
    REQUIRE(store.rebuild_registry().is_error());
}

TEST_CASE("ProjectStore refuses malformed projects and writes from read-only handles",
          "[unit][project][store][defensive]") {
    TempRoot temp;
    REQUIRE(ProjectStore::create(
                ProjectCreateOptions{.root = temp.path, .name = "../bad", .asset_id_generator = {}})
                .is_error());
    REQUIRE(ProjectStore::open(temp.path / "missing", ProjectOpenMode::kReadOnly).is_error());

    auto created = ProjectStore::create(
        ProjectCreateOptions{.root = temp.path, .name = "readonly", .asset_id_generator = {}});
    REQUIRE(created.ok());
    created = Result<ProjectStore>::Error(ErrorCode::kUnknown, "release writer");
    auto reader = ProjectStore::open(temp.path, ProjectOpenMode::kReadOnly);
    REQUIRE(reader.ok());
    auto asset = asset_fixture("22222222-2222-4222-8222-222222222222", "Denied");
    REQUIRE(reader.value().write_asset(asset, "Assets/Blueprints/denied.oobp.json").is_error());
}
