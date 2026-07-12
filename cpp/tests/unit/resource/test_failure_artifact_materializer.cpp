#include "openocean/resource/failure_artifact_materializer.hpp"
#include "openocean/resource/resource_manager.hpp"

#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <fstream>

namespace fs = std::filesystem;
using namespace openocean::resource;

namespace {

struct TempTree {
    fs::path root = fs::temp_directory_path() / "oo_failure_artifact_test";

    TempTree() {
        std::error_code ec;
        fs::remove_all(root, ec);
        REQUIRE(fs::create_directories(root));
    }

    ~TempTree() {
        std::error_code ec;
        fs::remove_all(root, ec);
    }
};

void write_file(const fs::path& path, std::string_view content) {
    fs::create_directories(path.parent_path());
    std::ofstream stream(path, std::ios::binary | std::ios::trunc);
    REQUIRE(stream.good());
    stream.write(content.data(), static_cast<std::streamsize>(content.size()));
    REQUIRE(stream.good());
}

}  // namespace

TEST_CASE("FailureArtifactMaterializer copies bounded diagnostics and writes manifest",
          "[resource][unit]") {
    TempTree tree;
    const auto source = tree.root / "worker";
    write_file(source / "stderr.txt", "worker failed");
    write_file(source / "nested" / "request.json", "{\"id\":7}");

    FailureArtifactMaterializer materializer;
    auto report = materializer.materialize({source}, tree.root / "run.failure_artifacts");

    REQUIRE(report.ok());
    CHECK(report.value().copied_files == 2);
    CHECK(report.value().skipped_files == 0);
    CHECK(report.value().error_files == 0);
    CHECK(report.value().copied_bytes == 21);
    CHECK(fs::is_regular_file(report.value().manifest_path));
    REQUIRE(report.value().items.size() == 2);
    for (const auto& item : report.value().items) {
        CHECK(item.outcome == FailureArtifactOutcome::kCopied);
        CHECK(item.digest.size() == 64);
        CHECK(fs::is_regular_file(report.value().artifact_root / item.materialized_relative_path));
    }
}

TEST_CASE("FailureArtifactMaterializer records over-budget files without copying",
          "[resource][unit]") {
    TempTree tree;
    const auto source = tree.root / "worker";
    write_file(source / "large.bin", "0123456789");

    FailureArtifactLimits limits;
    limits.max_files = 4;
    limits.max_total_bytes = 5;
    FailureArtifactMaterializer materializer(limits);
    auto report = materializer.materialize({source}, tree.root / "run.failure_artifacts");

    REQUIRE(report.ok());
    CHECK(report.value().copied_files == 0);
    CHECK(report.value().skipped_files == 1);
    REQUIRE(report.value().items.size() == 1);
    CHECK(report.value().items.front().outcome == FailureArtifactOutcome::kSkipped);
    CHECK(report.value().items.front().message.find("budget") != std::string::npos);
    CHECK_FALSE(fs::exists(report.value().artifact_root / "root_0" / "large.bin"));
    CHECK(fs::is_regular_file(report.value().manifest_path));
}

TEST_CASE("ResourceManager exposes a stable snapshot of managed directories",
          "[resource][unit]") {
    ResourceManager manager;
    const auto first = manager.create_temp_dir("oo_snapshot_a_");
    const auto second = manager.create_temp_dir("oo_snapshot_b_");

    const auto paths = manager.managed_temp_directories();

    REQUIRE(paths.size() == 2);
    CHECK(paths[0] == fs::path(first));
    CHECK(paths[1] == fs::path(second));
    manager.force_release_all();
}

TEST_CASE("Failure resource finalization materializes then releases every managed directory",
          "[resource][unit]") {
    TempTree tree;
    ResourceManager manager;
    const auto managed = fs::path(manager.create_temp_dir("oo_failure_finalize_"));
    write_file(managed / "diagnostic.txt", "failure evidence");

    auto report = finalize_failure_resources(
        manager, tree.root / "run.failure_artifacts", FailureArtifactLimits{});

    REQUIRE(report.ok());
    CHECK(report.value().copied_files == 1);
    CHECK_FALSE(fs::exists(managed));
    CHECK(manager.active_resource_count() == 0);
    CHECK(fs::is_regular_file(report.value().manifest_path));
}

TEST_CASE("FailureArtifactMaterializer rejects overlapping source and destination trees",
          "[resource][unit][defensive]") {
    TempTree tree;
    const auto source = tree.root / "worker";
    write_file(source / "diagnostic.txt", "failure evidence");
    FailureArtifactMaterializer materializer;

    auto nested_destination = materializer.materialize({source}, source / "artifacts");

    REQUIRE(nested_destination.is_error());
    CHECK(nested_destination.status().code() == openocean::ErrorCode::kInvalidArgument);
    CHECK_FALSE(fs::exists(source / "artifacts"));
}

TEST_CASE("FailureArtifactMaterializer refuses a pre-existing audit directory",
          "[resource][unit][defensive]") {
    TempTree tree;
    const auto source = tree.root / "worker";
    const auto destination = tree.root / "existing.failure_artifacts";
    write_file(source / "diagnostic.txt", "failure evidence");
    write_file(destination / "stale.txt", "stale evidence");

    auto report = FailureArtifactMaterializer{}.materialize({source}, destination);

    REQUIRE(report.is_error());
    CHECK(report.status().code() == openocean::ErrorCode::kInvalidArgument);
    CHECK(fs::is_regular_file(destination / "stale.txt"));
    CHECK_FALSE(fs::exists(destination / "manifest.json"));
}
