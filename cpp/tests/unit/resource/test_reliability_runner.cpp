#include <catch2/catch_test_macros.hpp>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <nlohmann/json.hpp>
#include <sstream>

#ifndef OO_RELIABILITY_RUNNER_PATH
#define OO_RELIABILITY_RUNNER_PATH ""
#endif
#ifndef OO_PROCESS_POOL_MOCK_WORKER_PATH
#define OO_PROCESS_POOL_MOCK_WORKER_PATH ""
#endif

namespace fs = std::filesystem;

namespace {

std::string quote(const fs::path& path) { return "\"" + path.string() + "\""; }

std::string read_text(const fs::path& path) {
    std::ifstream stream(path, std::ios::binary);
    std::ostringstream out;
    out << stream.rdbuf();
    return out.str();
}

}  // namespace

TEST_CASE("Reliability runner short override emits non-certified auditable evidence",
          "[unit][reliability]") {
    REQUIRE(fs::is_regular_file(OO_RELIABILITY_RUNNER_PATH));
    REQUIRE(fs::is_regular_file(OO_PROCESS_POOL_MOCK_WORKER_PATH));
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    const auto root =
        fs::temp_directory_path() / ("oo_reliability_runner_test_" + std::to_string(stamp));
    fs::create_directories(root);
    const auto report_path = root / "report.json";
    const auto command = quote(OO_RELIABILITY_RUNNER_PATH) +
                         " --profile smoke --test-override --duration-ms 300 --seed 42 --worker " +
                         quote(OO_PROCESS_POOL_MOCK_WORKER_PATH) + " --output " +
                         quote(report_path);
#ifdef _WIN32
    const auto script_path = root / "run.cmd";
    {
        std::ofstream script(script_path, std::ios::binary | std::ios::trunc);
        script << "@echo off\r\n" << command << "\r\nexit /b %ERRORLEVEL%\r\n";
    }
    const int exit_code = std::system(quote(script_path).c_str());
#else
    const int exit_code = std::system(command.c_str());
#endif

    REQUIRE(exit_code == 0);
    REQUIRE(fs::is_regular_file(report_path));
    const auto report = nlohmann::json::parse(read_text(report_path));
    CHECK(report.at("format") == "openocean.reliability_report");
    CHECK(report.at("profile") == "smoke");
    CHECK(report.at("seed") == 42);
    CHECK(report.at("certified") == false);
    CHECK(report.at("test_override") == true);
    CHECK(report.at("duration_ms").get<std::uint64_t>() >= 300);
    CHECK(report.at("iterations").get<std::uint64_t>() > 0);
    CHECK(report.at("faults").at("injected").get<std::uint64_t>() > 0);
    CHECK(report.at("faults").at("unexpected").get<std::uint64_t>() == 0);
    CHECK(report.at("final_resources").at("quiescent") == true);
    CHECK(report.at("peak_resources").at("active_process_workers").get<std::uint64_t>() > 0);
    CHECK(report.at("peak_resources").at("active_worker_leases").get<std::uint64_t>() > 0);
    CHECK(report.at("trace").at("digest").get<std::string>().size() == 64);
    CHECK(fs::is_regular_file(report.at("trace").at("path").get<std::string>()));
    CHECK(report.at("snapshot").at("digest").get<std::string>().size() == 64);
    CHECK(fs::is_regular_file(report.at("snapshot").at("path").get<std::string>()));

    std::error_code ec;
    fs::remove_all(root, ec);
}
