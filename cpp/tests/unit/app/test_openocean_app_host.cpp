#include "openocean/plugin/sdk.hpp"

#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

using namespace openocean;

namespace {

struct TempRoot {
    TempRoot() {
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        path = std::filesystem::temp_directory_path() /
               ("openocean_app_host_test_" + std::to_string(stamp));
        std::filesystem::create_directories(path);
    }

    ~TempRoot() {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
    }

    std::filesystem::path path;
};

void write_text(const std::filesystem::path& path, std::string_view text) {
    std::filesystem::create_directories(path.parent_path());
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    REQUIRE(file.is_open());
    file << text;
}

std::string read_text(const std::filesystem::path& path) {
    std::ifstream file(path, std::ios::binary);
    REQUIRE(file.is_open());
    std::ostringstream buffer;
    buffer << file.rdbuf();
    return buffer.str();
}

std::string shell_quote(const std::filesystem::path& path) {
    return "\"" + path.string() + "\"";
}

int invoke_app_host(const std::vector<std::string>& args,
                    const std::filesystem::path& stdout_path,
                    const std::filesystem::path& stderr_path) {
    const std::filesystem::path executable = OO_APP_HOST_PATH;
    REQUIRE(std::filesystem::is_regular_file(executable));
    std::ostringstream command;
    command << shell_quote(executable);
    for (const auto& arg : args) command << " " << shell_quote(arg);
    command << " > " << shell_quote(stdout_path)
            << " 2> " << shell_quote(stderr_path);

#ifdef _WIN32
    const auto script_path = stdout_path.string() + ".cmd";
    write_text(script_path, "@echo off\r\n" + command.str() + "\r\nexit /b %ERRORLEVEL%\r\n");
    return std::system(shell_quote(script_path).c_str());
#else
    const auto script_path = stdout_path.string() + ".sh";
    write_text(script_path, command.str() + "\n");
    return std::system(("sh " + shell_quote(script_path)).c_str());
#endif
}

std::filesystem::path build_mock_bellhop_apkg(const TempRoot& temp) {
    const std::filesystem::path worker = OO_PROCESS_POOL_MOCK_WORKER_PATH;
    REQUIRE(std::filesystem::is_regular_file(worker));
    auto package = plugin::build_bellhop2d_process_worker_package(worker.string());
    REQUIRE(package.ok());
    const auto apkg = temp.path / "bellhop.apkg";
    auto built = plugin::build_apkg_package(package, apkg);
    REQUIRE(built.ok());
    return apkg;
}

nlohmann::json parse_json_file(const std::filesystem::path& path) {
    auto json = nlohmann::json::parse(read_text(path), nullptr, false);
    REQUIRE_FALSE(json.is_discarded());
    REQUIRE(json.is_object());
    return json;
}

}  // namespace

TEST_CASE("openocean_app_host probe reports empty and installed plugin stores",
          "[unit][app][host][plugin]") {
    TempRoot temp;
    const auto workspace = temp.path / "workspace";
    const auto store = temp.path / "store";
    const auto stdout_path = temp.path / "probe.stdout";
    const auto stderr_path = temp.path / "probe.stderr";

    REQUIRE(invoke_app_host({"probe",
                             "--workspace", workspace.string(),
                             "--plugin-store", store.string()},
                            stdout_path,
                            stderr_path) == 0);
    auto output = nlohmann::json::parse(read_text(stdout_path));
    REQUIRE(output.at("ok").get<bool>());
    REQUIRE(output.at("package_count") == 0);

    const auto apkg = build_mock_bellhop_apkg(temp);
    const auto scenario_path = temp.path / "install_scenario.json";
    const auto result_path = temp.path / "install_result.json";
    write_text(scenario_path,
               nlohmann::json{
                   {"commands", nlohmann::json::array({
                       nlohmann::json{
                           {"command", "install_plugin"},
                           {"apkg", apkg.string()},
                       },
                   })},
               }.dump());
    REQUIRE(invoke_app_host({"scenario", scenario_path.string(),
                             "--workspace", workspace.string(),
                             "--plugin-store", store.string(),
                             "--out", result_path.string()},
                            temp.path / "scenario.stdout",
                            temp.path / "scenario.stderr") == 0);

    REQUIRE(invoke_app_host({"probe",
                             "--workspace", workspace.string(),
                             "--plugin-store", store.string()},
                            temp.path / "probe_installed.stdout",
                            temp.path / "probe_installed.stderr") == 0);
    output = nlohmann::json::parse(read_text(temp.path / "probe_installed.stdout"));
    REQUIRE(output.at("ok").get<bool>());
    REQUIRE(output.at("package_count") == 1);
    REQUIRE(output.at("packages").at(0).at("plugin_id") ==
            "openocean.acoustic.bellhop2d");
}

TEST_CASE("openocean_app_host scenario drives the Application Facade E2E",
          "[unit][app][host][oob][facade]") {
    TempRoot temp;
    const auto workspace = temp.path / "workspace";
    const auto store = temp.path / "store";
    const auto apkg = build_mock_bellhop_apkg(temp);
    const auto scenario_path = temp.path / "scenario.json";
    const auto result_path = temp.path / "result.json";

    const auto scenario = nlohmann::json{
        {"commands", nlohmann::json::array({
            nlohmann::json{
                {"command", "create_session"},
                {"session_id", "host.session"},
            },
            nlohmann::json{
                {"command", "install_plugin"},
                {"apkg", apkg.string()},
            },
            nlohmann::json{
                {"command", "load_installed_sample"},
                {"session_id", "host.session"},
                {"plugin_id", "openocean.acoustic.bellhop2d"},
                {"plugin_version", "0.1.0"},
                {"node_id", "sample_node"},
            },
            nlohmann::json{
                {"command", "export_graph_json"},
                {"session_id", "host.session"},
                {"graph_path", "exported_graph.json"},
            },
            nlohmann::json{
                {"command", "validate_graph"},
                {"session_id", "host.session"},
            },
            nlohmann::json{
                {"command", "run_blocking"},
                {"session_id", "host.session"},
                {"run_id", "host-run"},
                {"workflow_name", "Headless host smoke"},
                {"snapshot", "snapshot.json"},
                {"report", "report.html"},
                {"write_report", true},
            },
            nlohmann::json{
                {"command", "events_since"},
                {"run_id", "host-run"},
                {"sequence", 0},
            },
            nlohmann::json{
                {"command", "run_status"},
                {"run_id", "host-run"},
            },
            nlohmann::json{
                {"command", "build_report"},
                {"snapshot", "snapshot.json"},
                {"report", "report_rebuilt.html"},
            },
            nlohmann::json{
                {"command", "close_session"},
                {"session_id", "host.session"},
            },
        })},
    };
    write_text(scenario_path, scenario.dump());

    REQUIRE(invoke_app_host({"scenario", scenario_path.string(),
                             "--workspace", workspace.string(),
                             "--plugin-store", store.string(),
                             "--out", result_path.string()},
                            temp.path / "host.stdout",
                            temp.path / "host.stderr") == 0);
    REQUIRE(read_text(temp.path / "host.stderr").empty());

    const auto result = parse_json_file(result_path);
    REQUIRE(result.at("ok").get<bool>());
    REQUIRE(result.at("commands").size() == 10);
    REQUIRE(result.at("commands").at(2).at("payload_bytes").get<std::size_t>() > 0U);
    REQUIRE_FALSE(result.at("commands").at(2).contains("payload_json"));
    REQUIRE(result.at("commands").at(3).at("graph_json").get<std::string>().find(
                "openocean.acoustic.bellhop2d") != std::string::npos);
    REQUIRE(result.at("commands").at(5).at("result").at("ok").get<bool>());
    REQUIRE(result.at("commands").at(6).at("event_count").get<std::size_t>() > 0U);
    REQUIRE(result.at("commands").at(7).at("result").at("run_id") == "host-run");

    const auto snapshot_path = workspace / "snapshot.json";
    const auto report_path = workspace / "report.html";
    const auto rebuilt_report_path = workspace / "report_rebuilt.html";
    const auto exported_graph_path = workspace / "exported_graph.json";
    REQUIRE(std::filesystem::is_regular_file(snapshot_path));
    REQUIRE(std::filesystem::is_regular_file(report_path));
    REQUIRE(std::filesystem::is_regular_file(rebuilt_report_path));
    REQUIRE(std::filesystem::is_regular_file(exported_graph_path));

    const auto snapshot = parse_json_file(snapshot_path);
    REQUIRE(snapshot.at("metadata").at("run_id") == "host-run");
    REQUIRE(snapshot.at("nodes").at(0).at("completed").get<bool>());
    REQUIRE(snapshot.at("nodes").at(0).at("plugin_id") ==
            "openocean.acoustic.bellhop2d");
    REQUIRE(read_text(report_path).find("openocean.acoustic.bellhop2d") !=
            std::string::npos);
}

TEST_CASE("openocean_app_host scenario reports structured failures",
          "[unit][app][host][defensive]") {
    TempRoot temp;
    const auto workspace = temp.path / "workspace";
    const auto scenario_path = temp.path / "bad_scenario.json";
    const auto result_path = temp.path / "bad_result.json";

    write_text(scenario_path,
               R"({"commands":[{"command":"unknown_command"}]})");
    REQUIRE(invoke_app_host({"scenario", scenario_path.string(),
                             "--workspace", workspace.string(),
                             "--out", result_path.string()},
                            temp.path / "bad.stdout",
                            temp.path / "bad.stderr") != 0);
    auto result = parse_json_file(result_path);
    REQUIRE_FALSE(result.at("ok").get<bool>());
    REQUIRE(result.at("failed_index") == 0);
    REQUIRE(result.at("commands").at(0).at("status").at("code") == "InvalidArgument");

    write_text(temp.path / "corrupt.json", "{not-json");
    REQUIRE(invoke_app_host({"scenario", (temp.path / "corrupt.json").string(),
                             "--workspace", workspace.string(),
                             "--out", (temp.path / "corrupt_result.json").string()},
                            temp.path / "corrupt.stdout",
                            temp.path / "corrupt.stderr") != 0);
    auto stdout_json = nlohmann::json::parse(read_text(temp.path / "corrupt.stdout"));
    REQUIRE_FALSE(stdout_json.at("ok").get<bool>());

    write_text(temp.path / "parent_file", "not a directory");
    write_text(temp.path / "empty_scenario.json", R"({"commands":[]})");
    REQUIRE(invoke_app_host({"scenario", (temp.path / "empty_scenario.json").string(),
                             "--workspace", workspace.string(),
                             "--out", (temp.path / "parent_file" / "result.json").string()},
                            temp.path / "bad_out.stdout",
                            temp.path / "bad_out.stderr") != 0);
    stdout_json = nlohmann::json::parse(read_text(temp.path / "bad_out.stdout"));
    REQUIRE_FALSE(stdout_json.at("ok").get<bool>());
}
