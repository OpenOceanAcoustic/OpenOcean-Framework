#include "openocean/resource/failure_artifact_materializer.hpp"
#include "openocean/resource/resource_manager.hpp"

#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <fstream>
#include <chrono>
#include <algorithm>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace fs = std::filesystem;
using namespace openocean::resource;

namespace {

struct TempTree {
    fs::path root;

    TempTree() {
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        root = fs::temp_directory_path() /
               ("oo_failure_artifact_test_" + std::to_string(stamp));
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

TEST_CASE("FailureArtifactMaterializer validates budgets roots and source kinds",
          "[resource][unit][defensive]") {
    TempTree tree;
    FailureArtifactLimits no_files;
    no_files.max_files = 0;
    CHECK(FailureArtifactMaterializer(no_files).materialize({}, tree.root / "no-files").is_error());
    FailureArtifactLimits no_bytes;
    no_bytes.max_total_bytes = 0;
    CHECK(FailureArtifactMaterializer(no_bytes).materialize({}, tree.root / "no-bytes").is_error());
    CHECK(FailureArtifactMaterializer{}.materialize({}, {}).is_error());

    const auto parent_file = tree.root / "parent-file";
    write_file(parent_file, "not a directory");
    auto bad_destination = FailureArtifactMaterializer{}.materialize(
        {}, parent_file / "failure_artifacts");
    REQUIRE(bad_destination.is_error());
    CHECK(bad_destination.status().code() == openocean::ErrorCode::kIoError);

    const auto source_file = tree.root / "source-file.txt";
    write_file(source_file, "not a source directory");
    auto bad_sources = FailureArtifactMaterializer{}.materialize(
        {tree.root / "missing", source_file}, tree.root / "bad-sources.failure_artifacts");
    REQUIRE(bad_sources.ok());
    CHECK(bad_sources.value().copied_files == 0);
    CHECK(bad_sources.value().error_files == 2);
    REQUIRE(bad_sources.value().items.size() == 2);
    CHECK(bad_sources.value().items[0].outcome == FailureArtifactOutcome::kError);
    CHECK(bad_sources.value().items[1].outcome == FailureArtifactOutcome::kError);
    CHECK(fs::is_regular_file(bad_sources.value().manifest_path));
}

TEST_CASE("FailureArtifactMaterializer enforces file count budget",
          "[resource][unit][defensive]") {
    TempTree tree;
    const auto source = tree.root / "worker";
    write_file(source / "a.txt", "a");
    write_file(source / "b.txt", "b");
    FailureArtifactLimits limits;
    limits.max_files = 1;
    limits.max_total_bytes = 1024;

    auto report = FailureArtifactMaterializer(limits).materialize(
        {source}, tree.root / "count.failure_artifacts");

    REQUIRE(report.ok());
    CHECK(report.value().copied_files == 1);
    CHECK(report.value().skipped_files == 1);
    CHECK(report.value().items[1].message.find("file count") != std::string::npos);
}

TEST_CASE("FailureArtifactMaterializer skips symbolic link entries and rejects link roots",
          "[resource][unit][defensive]") {
    TempTree tree;
    const auto source = tree.root / "worker";
    const auto external = tree.root / "external.txt";
    write_file(source / "safe.txt", "safe");
    write_file(external, "outside");
    std::error_code ec;
    fs::create_symlink(external, source / "external-link", ec);
    if (ec) {
        SKIP("symbolic link creation is unavailable on this Windows configuration");
        return;
    }

    auto report = FailureArtifactMaterializer{}.materialize(
        {source}, tree.root / "links.failure_artifacts");
    REQUIRE(report.ok());
    CHECK(report.value().copied_files == 1);
    CHECK(report.value().skipped_files == 1);
    CHECK(std::any_of(report.value().items.begin(), report.value().items.end(),
        [](const auto& item) { return item.message.find("symbolic") != std::string::npos; }));

    const auto destination_target = tree.root / "destination-target";
    fs::create_directories(destination_target);
    const auto destination_link = tree.root / "destination-link";
    fs::create_directory_symlink(destination_target, destination_link, ec);
    REQUIRE_FALSE(ec);
    auto linked_destination = FailureArtifactMaterializer{}.materialize(
        {source}, destination_link);
    REQUIRE(linked_destination.is_error());
    CHECK(linked_destination.status().message().find("symbolic") != std::string::npos);

    const auto source_link = tree.root / "source-link";
    fs::create_directory_symlink(source, source_link, ec);
    REQUIRE_FALSE(ec);
    auto linked_source = FailureArtifactMaterializer{}.materialize(
        {source_link}, tree.root / "linked-source.failure_artifacts");
    REQUIRE(linked_source.ok());
    CHECK(linked_source.value().error_files == 1);
}

#ifdef _WIN32
TEST_CASE("FailureArtifactMaterializer records an exclusively locked source file",
          "[resource][unit][defensive]") {
    TempTree tree;
    const auto source = tree.root / "worker";
    const auto locked_path = source / "locked.txt";
    write_file(locked_path, "locked evidence");
    const HANDLE handle = CreateFileW(locked_path.c_str(),
                                      GENERIC_READ,
                                      0,
                                      nullptr,
                                      OPEN_EXISTING,
                                      FILE_ATTRIBUTE_NORMAL,
                                      nullptr);
    REQUIRE(handle != INVALID_HANDLE_VALUE);

    auto report = FailureArtifactMaterializer{}.materialize(
        {source}, tree.root / "locked.failure_artifacts");

    CloseHandle(handle);
    REQUIRE(report.ok());
    CHECK(report.value().copied_files == 0);
    CHECK(report.value().error_files == 1);
    REQUIRE(report.value().items.size() == 1);
    CHECK(report.value().items.front().outcome == FailureArtifactOutcome::kError);
    CHECK(report.value().items.front().message.find("open") != std::string::npos);
}
#endif
