#include <catch2/catch_test_macros.hpp>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <system_error>

#include "openocean/resource/atomic_file_writer.hpp"

using namespace openocean;
using namespace openocean::resource;

namespace {

struct TempRoot {
    TempRoot() {
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        path = std::filesystem::temp_directory_path() /
               ("openocean_atomic_writer_" + std::to_string(stamp));
        std::filesystem::create_directories(path);
    }

    ~TempRoot() {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
    }

    std::filesystem::path path;
};

std::string read_text(const std::filesystem::path& path) {
    std::ifstream file(path, std::ios::binary);
    REQUIRE(file.is_open());
    std::ostringstream buffer;
    buffer << file.rdbuf();
    return buffer.str();
}

}  // namespace

TEST_CASE("AtomicFileWriter commits atomically and exposes defensive states",
          "[unit][resource][defensive]") {
    TempRoot temp;
    const auto target = temp.path / "snapshot.json";

    AtomicFileWriter writer(target.string());
    REQUIRE(writer.target_path() == target);
    REQUIRE_FALSE(writer.is_open());
    REQUIRE_FALSE(writer.committed());
    REQUIRE(writer.write(nullptr, 0).is_error());
    REQUIRE(writer.commit().is_error());

    REQUIRE(writer.open().ok());
    REQUIRE(writer.is_open());
    REQUIRE(writer.open().is_error());
    REQUIRE(writer.write(nullptr, 12).is_error());
    REQUIRE(writer.write("ignored", 0).ok());
    const std::string body = R"({"ok":true})";
    REQUIRE(writer.write(body.data(), body.size()).ok());
    REQUIRE(writer.commit().ok());
    REQUIRE(writer.committed());
    REQUIRE_FALSE(writer.is_open());
    REQUIRE(read_text(target) == body);
}

TEST_CASE("AtomicFileWriter rolls back uncommitted temp files and supports moves",
          "[unit][resource][defensive]") {
    TempRoot temp;
    const auto rollback_target = temp.path / "rollback.txt";
    {
        AtomicFileWriter writer(rollback_target.string());
        REQUIRE(writer.open().ok());
        const std::string body = "temporary";
        REQUIRE(writer.write(body.data(), body.size()).ok());
        writer.rollback();
        REQUIRE_FALSE(writer.is_open());
    }
    REQUIRE_FALSE(std::filesystem::exists(rollback_target));

    const auto move_target = temp.path / "move.txt";
    AtomicFileWriter writer(move_target.string());
    REQUIRE(writer.open().ok());
    AtomicFileWriter moved(std::move(writer));
    const std::string first = "moved";
    REQUIRE(moved.write(first.data(), first.size()).ok());
    REQUIRE(moved.commit().ok());
    REQUIRE(read_text(move_target) == first);

    const auto assign_target = temp.path / "assign.txt";
    AtomicFileWriter assigned(assign_target.string());
    AtomicFileWriter replacement(assign_target.string());
    REQUIRE(replacement.open().ok());
    assigned = std::move(replacement);
    const std::string second = "assigned";
    REQUIRE(assigned.write(second.data(), second.size()).ok());
    REQUIRE(assigned.commit().ok());
    REQUIRE(read_text(assign_target) == second);
}

TEST_CASE("AtomicFileWriter reports open failures for missing parent directories",
          "[unit][resource][defensive]") {
    TempRoot temp;
    const auto target = temp.path / "missing" / "nested" / "file.txt";
    AtomicFileWriter writer(target.string());
    REQUIRE(writer.open().is_error());
}

#ifdef _WIN32
TEST_CASE("AtomicFileWriter preserves Unicode Windows project paths", "[unit][resource][unicode]") {
    TempRoot temp;
    const auto directory = temp.path / L"蓝图项目";
    std::filesystem::create_directories(directory);
    const auto target = directory / L"资产.json";
    AtomicFileWriter writer(target);
    REQUIRE(writer.open().ok());
    const std::string body = R"({"unicode":true})";
    REQUIRE(writer.write(body.data(), body.size()).ok());
    REQUIRE(writer.commit().ok());
    REQUIRE(read_text(target) == body);
}
#endif

TEST_CASE("AtomicFileWriter reports cleanup failure and retains the path for retry",
          "[resource][defensive]") {
    TempRoot root;
    const auto parent = root.path / "parent";
    const auto parked = root.path / "parked";
    std::filesystem::create_directory(parent);
    AtomicFileWriter writer(parent / "result");
    REQUIRE(writer.open().ok());
    REQUIRE(writer.write("hello", 5).ok());
    // Close before moving the directory (also valid on Windows).
    REQUIRE(writer.rollback_checked().ok());
    REQUIRE(writer.open().ok());
    REQUIRE(writer.write("hello", 5).ok());
    // A failed rename leaves a closed temporary file available for rollback.
    std::filesystem::create_directory(parent / "result");
    REQUIRE(writer.commit().is_error());
    REQUIRE_FALSE(writer.committed());
    std::filesystem::rename(parent, parked);
    {
        std::ofstream blocker(parent);
        blocker << "blocking path component";
    }
    REQUIRE(writer.rollback_checked().is_error());
    const auto failures = AtomicFileWriter::cleanup_failure_count();
    writer.rollback();
    REQUIRE(AtomicFileWriter::cleanup_failure_count() == failures + 1);
    REQUIRE(std::filesystem::remove(parent));
    std::filesystem::rename(parked, parent);
    REQUIRE(writer.rollback_checked().ok());
    REQUIRE(writer.rollback_checked().ok());
    REQUIRE(std::filesystem::is_empty(parent / "result"));
    REQUIRE(std::distance(std::filesystem::directory_iterator(parent),
                          std::filesystem::directory_iterator{}) == 1);
}

TEST_CASE(
    "AtomicFileWriter accepts relative output and never overwrites a committed file on reopen",
    "[resource]") {
    TempRoot root;
    struct WorkingDirectory {
        std::filesystem::path previous = std::filesystem::current_path();
        ~WorkingDirectory() { std::filesystem::current_path(previous); }
    } working_directory;
    std::filesystem::current_path(root.path);
    const std::filesystem::path target("result.txt");
    AtomicFileWriter writer(target);
    REQUIRE(writer.open().ok());
    REQUIRE(writer.write("complete", 8).ok());
    REQUIRE(writer.commit().ok());
    REQUIRE(writer.committed());
    REQUIRE(writer.open().is_error());
    REQUIRE(read_text(target) == "complete");
}
