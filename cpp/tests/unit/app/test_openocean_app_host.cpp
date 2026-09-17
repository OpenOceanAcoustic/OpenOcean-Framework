#include <catch2/catch_test_macros.hpp>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <nlohmann/json.hpp>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#include "openocean/plugin/sdk.hpp"
#include "openocean/project/models.hpp"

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

std::string shell_quote(const std::filesystem::path& path) { return "\"" + path.string() + "\""; }

int invoke_app_host(const std::vector<std::string>& args, const std::filesystem::path& stdout_path,
                    const std::filesystem::path& stderr_path) {
    const std::filesystem::path executable = OO_APP_HOST_PATH;
    REQUIRE(std::filesystem::is_regular_file(executable));
    std::ostringstream command;
    command << shell_quote(executable);
    for (const auto& arg : args) command << " " << shell_quote(arg);
    command << " > " << shell_quote(stdout_path) << " 2> " << shell_quote(stderr_path);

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

int invoke_app_host_with_stdin(const std::vector<std::string>& args,
                               const std::filesystem::path& stdin_path,
                               const std::filesystem::path& stdout_path,
                               const std::filesystem::path& stderr_path) {
    const std::filesystem::path executable = OO_APP_HOST_PATH;
    REQUIRE(std::filesystem::is_regular_file(executable));
    std::ostringstream command;
    command << shell_quote(executable);
    for (const auto& arg : args) command << " " << shell_quote(arg);
    command << " < " << shell_quote(stdin_path) << " > " << shell_quote(stdout_path) << " 2> "
            << shell_quote(stderr_path);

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

std::filesystem::path build_mock_process_apkg(const TempRoot& temp) {
    const std::filesystem::path worker = OO_PROCESS_POOL_MOCK_WORKER_PATH;
    REQUIRE(std::filesystem::is_regular_file(worker));
    auto package = plugin::build_core_chain_process_worker_package(worker.string());
    REQUIRE(package.ok());
    const auto apkg = temp.path / "core-chain.apkg";
    auto built = plugin::build_apkg_package(package, apkg);
    REQUIRE(built.ok());
    return apkg;
}

std::filesystem::path build_identity_composite_apkg(const TempRoot& temp) {
    const auto asset_id = project::AssetId::parse("33333333-3333-4333-8333-333333333333");
    REQUIRE(asset_id.ok());
    blueprint::Pin input;
    input.id = "internal_input";
    input.display_name = "Input";
    input.direction = blueprint::PinDirection::kOutput;
    input.kind = blueprint::PinKind::kData;
    input.schema_id = std::string(plugin::kArithmeticRequestSchemaId);
    input.type_id = std::string(plugin::kArithmeticRequestTypeId);
    blueprint::Node entry;
    entry.id = "entry";
    entry.manifest_node_id = "Builtin.Language";
    entry.language.kind = blueprint::LanguageNodeKind::kEntry;
    entry.outputs.push_back(input);

    auto output = input;
    output.id = "internal_output";
    output.direction = blueprint::PinDirection::kInput;
    blueprint::Node ret;
    ret.id = "return";
    ret.manifest_node_id = "Builtin.Language";
    ret.language.kind = blueprint::LanguageNodeKind::kReturn;
    ret.inputs.push_back(output);

    blueprint::Graph graph;
    graph.id = "host.composite.identity";
    REQUIRE(graph.add_node(entry));
    REQUIRE(graph.add_node(ret));
    blueprint::Edge edge;
    edge.id = "identity";
    edge.from_node_id = "entry";
    edge.from_pin_id = "internal_input";
    edge.to_node_id = "return";
    edge.to_pin_id = "internal_output";
    REQUIRE(graph.add_edge(edge));
    auto document = blueprint::BlueprintDocument::from_graph(std::move(graph));
    REQUIRE(document.ok());

    project::BlueprintAsset asset;
    asset.asset_id = asset_id.value();
    asset.asset_type = "function_blueprint";
    asset.display_name = "Host Identity Composite";
    asset.document = document.value();
    asset.language.callable.kind = blueprint::CallableKind::kProcedure;
    asset.language.callable.signature_id = "host.composite.identity";
    REQUIRE(asset.validate().ok());
    write_text(temp.path / "authoring/assets/identity.oobp.json", asset.to_json());
    auto execution_digest = asset.document.compute_execution_digest();
    REQUIRE(execution_digest.ok());

    plugin::PluginPackageSpec spec;
    spec.format = std::string(plugin::kPluginPackageSpecV2Format);
    spec.plugin = plugin::build_arithmetic_example_plugin_package();
    spec.plugin.spec.plugin_id = "openocean.test.host.composite";
    spec.plugin.spec.name = "Host Identity Composite";
    spec.nodes.push_back(plugin::PackageNodeContract{
        std::string(plugin::kArithmeticExampleNodeId), plugin::PluginNodeRole::kAlgorithm,
        std::nullopt, plugin::PluginNodeActivationMode::kExecAction});
    spec.execution.kind = plugin::PackageExecutionKind::kBlueprintProgram;
    spec.execution.composite = plugin::CompositeProgramSpec{
        .root_asset_path = "assets/identity.oobp.json",
        .root_asset_id = asset.asset_id.value(),
        .content_digest = asset.document.content_digest,
        .execution_digest = execution_digest.value(),
        .max_call_depth = 8,
        .assets = {},
        .public_bindings = {{.public_pin_id = "input",
                             .direction = plugin::CompositePortDirection::kInput,
                             .kind = plugin::CompositePortKind::kData,
                             .schema_id = std::string(plugin::kArithmeticRequestSchemaId),
                             .type_id = std::string(plugin::kArithmeticRequestTypeId),
                             .internal_asset_id = asset.asset_id.value(),
                             .internal_node_id = "entry",
                             .internal_pin_id = "internal_input",
                             .field_path = ""},
                            {.public_pin_id = "output",
                             .direction = plugin::CompositePortDirection::kOutput,
                             .kind = plugin::CompositePortKind::kData,
                             .schema_id = std::string(plugin::kArithmeticRequestSchemaId),
                             .type_id = std::string(plugin::kArithmeticRequestTypeId),
                             .internal_asset_id = asset.asset_id.value(),
                             .internal_node_id = "return",
                             .internal_pin_id = "internal_output",
                             .field_path = ""}},
        .dependencies = {}};
    plugin::CompositeApkgBuildOptions options;
    options.authoring_root = temp.path / "authoring";
    auto built =
        plugin::build_composite_apkg_archive(spec, temp.path / "host-composite.apkg", options);
    REQUIRE(built.ok());
    return built.value().package_root;
}

nlohmann::json parse_json_file(const std::filesystem::path& path) {
    auto json = nlohmann::json::parse(read_text(path), nullptr, false);
    REQUIRE_FALSE(json.is_discarded());
    REQUIRE(json.is_object());
    return json;
}

std::vector<nlohmann::json> parse_ndjson_file(const std::filesystem::path& path) {
    std::ifstream file(path, std::ios::binary);
    REQUIRE(file.is_open());
    std::vector<nlohmann::json> lines;
    std::string line;
    while (std::getline(file, line)) {
        if (line.empty()) continue;
        auto json = nlohmann::json::parse(line, nullptr, false);
        REQUIRE_FALSE(json.is_discarded());
        REQUIRE(json.is_object());
        lines.push_back(std::move(json));
    }
    return lines;
}

}  // namespace

TEST_CASE("openocean_app_host probe reports empty and installed plugin stores",
          "[unit][app][host][plugin]") {
    TempRoot temp;
    const auto workspace = temp.path / "workspace";
    const auto store = temp.path / "store";
    const auto stdout_path = temp.path / "probe.stdout";
    const auto stderr_path = temp.path / "probe.stderr";

    REQUIRE(invoke_app_host(
                {"probe", "--workspace", workspace.string(), "--plugin-store", store.string()},
                stdout_path, stderr_path) == 0);
    auto output = nlohmann::json::parse(read_text(stdout_path));
    REQUIRE(output.at("ok").get<bool>());
    REQUIRE(output.at("package_count") == 0);

    const auto apkg = build_mock_process_apkg(temp);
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
               }
                   .dump());
    REQUIRE(invoke_app_host({"scenario", scenario_path.string(), "--workspace", workspace.string(),
                             "--plugin-store", store.string(), "--out", result_path.string()},
                            temp.path / "scenario.stdout", temp.path / "scenario.stderr") == 0);

    REQUIRE(invoke_app_host(
                {"probe", "--workspace", workspace.string(), "--plugin-store", store.string()},
                temp.path / "probe_installed.stdout", temp.path / "probe_installed.stderr") == 0);
    output = nlohmann::json::parse(read_text(temp.path / "probe_installed.stdout"));
    REQUIRE(output.at("ok").get<bool>());
    REQUIRE(output.at("package_count") == 1);
    REQUIRE(output.at("packages").at(0).at("plugin_id") == "openocean.example.core_chain");
}

TEST_CASE("openocean_app_host owns plugin replace and uninstall commands",
          "[unit][app][host][plugin][lifecycle]") {
    TempRoot temp;
    const auto workspace = temp.path / "workspace";
    const auto store = temp.path / "store";
    const auto apkg = build_mock_process_apkg(temp);
    const auto scenario_path = temp.path / "plugin_lifecycle.json";
    const auto result_path = temp.path / "plugin_lifecycle_result.json";
    write_text(
        scenario_path,
        nlohmann::json{
            {"commands",
             nlohmann::json::array({
                 nlohmann::json{{"command", "install_plugin"}, {"apkg", apkg.string()}},
                 nlohmann::json{
                     {"command", "install_plugin"}, {"apkg", apkg.string()}, {"mode", "replace"}},
                 nlohmann::json{{"command", "uninstall_plugin"},
                                {"plugin_id", "openocean.example.core_chain"},
                                {"plugin_version", "1.0.0"}},
             })},
        }
            .dump());

    REQUIRE(invoke_app_host({"scenario", scenario_path.string(), "--workspace", workspace.string(),
                             "--plugin-store", store.string(), "--out", result_path.string()},
                            temp.path / "lifecycle.stdout", temp.path / "lifecycle.stderr") == 0);
    const auto result = parse_json_file(result_path);
    REQUIRE(result.at("ok").get<bool>());
    REQUIRE(result.at("commands").size() == 3);
    REQUIRE(result.at("commands").at(1).at("generation").get<std::uint64_t>() >= 2U);
    REQUIRE(result.at("commands").at(2).at("plugin_id") == "openocean.example.core_chain");

    REQUIRE(invoke_app_host(
                {"probe", "--workspace", workspace.string(), "--plugin-store", store.string()},
                temp.path / "empty.stdout", temp.path / "empty.stderr") == 0);
    const auto probe = nlohmann::json::parse(read_text(temp.path / "empty.stdout"));
    REQUIRE(probe.at("package_count") == 0);
}

TEST_CASE("openocean_app_host exposes composite package authoring commands",
          "[unit][app][host][plugin][composite][project]") {
    TempRoot temp;
    const auto workspace = temp.path / "workspace";
    const auto store = temp.path / "store";
    const auto apkg = build_identity_composite_apkg(temp);
    const auto project_root = workspace / "projects/composite";

    const auto prepare_scenario = temp.path / "composite_prepare.json";
    const auto prepare_result = temp.path / "composite_prepare_result.json";
    write_text(
        prepare_scenario,
        nlohmann::json{
            {"commands", nlohmann::json::array({
                             nlohmann::json{{"command", "install_plugin"}, {"apkg", apkg.string()}},
                             nlohmann::json{{"command", "inspect_composite_package"},
                                            {"plugin_id", "openocean.test.host.composite"}},
                             nlohmann::json{{"command", "resolve_package_dependency_graph"},
                                            {"plugin_id", "openocean.test.host.composite"}},
                             nlohmann::json{{"command", "create_project"},
                                            {"project_root", project_root.string()},
                                            {"name", "composite"}},
                             nlohmann::json{{"command", "list_blueprint_node_templates"}},
                         })}}
            .dump());
    REQUIRE(
        invoke_app_host({"scenario", prepare_scenario.string(), "--workspace", workspace.string(),
                         "--plugin-store", store.string(), "--out", prepare_result.string()},
                        temp.path / "composite_prepare.stdout",
                        temp.path / "composite_prepare.stderr") == 0);
    const auto prepared = parse_json_file(prepare_result);
    REQUIRE(prepared.at("ok").get<bool>());
    REQUIRE(prepared.at("commands").at(1).at("inspection").at("assets").size() == 1);
    REQUIRE(prepared.at("commands").at(2).at("dependency_graph").at("nodes").size() == 1);
    const auto project_id =
        prepared.at("commands").at(3).at("project").at("project_id").get<std::string>();
    const auto& templates = prepared.at("commands").at(4).at("templates");
    REQUIRE(std::any_of(templates.begin(), templates.end(), [](const auto& item) {
        return item.value("plugin_id", "") == "openocean.test.host.composite" &&
               item.value("package_execution_kind", "") == "blueprint_program";
    }));

    const auto output_path = workspace / "exports/composites/derived.apkg";
    const auto author_scenario = temp.path / "composite_author.json";
    const auto author_result = temp.path / "composite_author_result.json";
    write_text(
        author_scenario,
        nlohmann::json{
            {"commands",
             nlohmann::json::array({
                 nlohmann::json{{"command", "open_project"},
                                {"project_root", project_root.string()}},
                 nlohmann::json{{"command", "derive_composite_to_project"},
                                {"project_id", project_id},
                                {"plugin_id", "openocean.test.host.composite"}},
                 nlohmann::json{{"command", "build_composite_package"},
                                {"project_id", project_id},
                                {"source_plugin_id", "openocean.test.host.composite"},
                                {"plugin_id", "openocean.test.host.composite.derived"},
                                {"plugin_version", "1.1.0"},
                                {"display_name", "Derived Host Composite"},
                                {"output_path", "composites/derived.apkg"}},
                 nlohmann::json{{"command", "validate_composite_package"},
                                {"package_path", output_path.string()},
                                {"profile", "static"}},
                 nlohmann::json{{"command", "build_composite_package"},
                                {"project_id", project_id},
                                {"project_root_asset_id", "33333333-3333-4333-8333-333333333333"},
                                {"plugin_id", "openocean.test.host.composite.fresh"},
                                {"plugin_version", "1.0.0"},
                                {"display_name", "Fresh Host Composite"},
                                {"output_path", "composites/fresh.apkg"}},
             })}}
            .dump());
    REQUIRE(invoke_app_host(
                {"scenario", author_scenario.string(), "--workspace", workspace.string(),
                 "--plugin-store", store.string(), "--out", author_result.string()},
                temp.path / "composite_author.stdout", temp.path / "composite_author.stderr") == 0);
    const auto authored = parse_json_file(author_result);
    REQUIRE(authored.at("ok").get<bool>());
    REQUIRE(authored.at("commands").at(1).at("derivation").at("asset_ids").size() == 1);
    REQUIRE(authored.at("commands").at(2).at("build").at("package_path") ==
            output_path.generic_string());
    REQUIRE(authored.at("commands").at(3).at("validation").at("ok").get<bool>());
    REQUIRE(
        authored.at("commands").at(4).at("build").at("package_digest").get<std::string>().size() >
        32U);
}

TEST_CASE("openocean_app_host scenario drives durable project asset transactions",
          "[unit][app][host][project]") {
    TempRoot temp;
    const auto workspace = temp.path / "workspace";
    const auto project_root = workspace / "projects/demo";
    const auto create_scenario = temp.path / "create_project.json";
    const auto create_result = temp.path / "create_project_result.json";
    write_text(
        create_scenario,
        nlohmann::json{{"commands", nlohmann::json::array({
                                        nlohmann::json{{"command", "create_project"},
                                                       {"project_root", project_root.string()},
                                                       {"name", "demo"}},
                                    })}}
            .dump());
    REQUIRE(invoke_app_host({"scenario", create_scenario.string(), "--workspace",
                             workspace.string(), "--out", create_result.string()},
                            temp.path / "create.stdout", temp.path / "create.stderr") == 0);
    const auto created = parse_json_file(create_result);
    const auto project_id =
        created.at("commands").at(0).at("project").at("project_id").get<std::string>();

    auto asset_id = project::AssetId::parse("22222222-2222-4222-8222-222222222222").value();
    blueprint::Graph graph;
    graph.id = "host.project.graph";
    blueprint::Node node;
    node.id = "value";
    node.manifest_node_id = "Builtin.Value.Number";
    REQUIRE(graph.add_node(std::move(node)));
    project::BlueprintAsset asset;
    asset.asset_id = asset_id;
    asset.display_name = "Main";
    asset.document = blueprint::BlueprintDocument::from_graph(std::move(graph)).value();

    const auto scenario_path = temp.path / "project_scenario.json";
    const auto result_path = temp.path / "project_result.json";
    write_text(
        scenario_path,
        nlohmann::json{
            {"commands",
             nlohmann::json::array({
                 nlohmann::json{{"command", "open_project"},
                                {"project_root", project_root.string()}},
                 nlohmann::json{{"command", "create_session"}, {"session_id", "project.session"}},
                 nlohmann::json{
                     {"command", "apply_blueprint_transaction"},
                     {"project_id", project_id},
                     {"transaction",
                      nlohmann::json{
                          {"transaction_id", "33333333-3333-4333-8333-333333333333"},
                          {"author", "test"},
                          {"expected_sequence", 0},
                          {"commands", nlohmann::json::array({nlohmann::json{
                                           {"kind", "create"},
                                           {"asset_id", asset_id.value()},
                                           {"relative_path", "Assets/Blueprints/main.oobp.json"},
                                           {"asset", nlohmann::json::parse(asset.to_json())},
                                       }})},
                      }}},
                 nlohmann::json{{"command", "bind_session_to_asset"},
                                {"session_id", "project.session"},
                                {"project_id", project_id},
                                {"asset_id", asset_id.value()}},
                 nlohmann::json{{"command", "apply_graph_patch"},
                                {"session_id", "project.session"},
                                {"expected_revision", 0},
                                {"operations", nlohmann::json::array({nlohmann::json{
                                                   {"kind", "set_node_payload_json"},
                                                   {"node_id", "value"},
                                                   {"payload_json", nlohmann::json{{"value", 9}}},
                                               }})}},
                 nlohmann::json{{"command", "project_history"}, {"project_id", project_id}},
                 nlohmann::json{{"command", "save_project_checkpoint"}, {"project_id", project_id}},
                 nlohmann::json{{"command", "empty_project_trash"}, {"project_id", project_id}},
             })}}
            .dump());
    REQUIRE(invoke_app_host({"scenario", scenario_path.string(), "--workspace", workspace.string(),
                             "--out", result_path.string()},
                            temp.path / "project.stdout", temp.path / "project.stderr") == 0);
    const auto result = parse_json_file(result_path);
    REQUIRE(result.at("ok").get<bool>());
    REQUIRE(result.at("commands").at(5).at("transactions").size() == 2);
    REQUIRE(result.at("commands").at(7).at("purged_count") == 0);
    REQUIRE(std::filesystem::exists(project_root / "Assets/Blueprints/main.oobp.json"));
}

TEST_CASE("openocean_app_host persists BlueprintDocument payload across sessions",
          "[unit][app][host][blueprint_document]") {
    TempRoot temp;
    const auto scenario_path = temp.path / "document_scenario.json";
    const auto result_path = temp.path / "document_result.json";
    const auto document_path = temp.path / "workspace" / "document.json";
    const nlohmann::json graph{
        {"id", "host.document.graph"},
        {"metadata",
         {{"name", "Host document"},
          {"version", 1},
          {"description", ""},
          {"ui", nlohmann::json::object()}}},
        {"nodes", nlohmann::json::array({nlohmann::json{
                      {"id", "value"},
                      {"manifest_node_id", "Builtin.Value.Number"},
                      {"display_name", "Value"},
                      {"plugin_id", "openocean.builtin"},
                      {"plugin_version", "1.0.0"},
                      {"abi_version", "m07"},
                      {"contract_version", 1},
                      {"inputs", nlohmann::json::array()},
                      {"outputs", nlohmann::json::array()},
                      {"metadata",
                       {{"position_x", 0.0},
                        {"position_y", 0.0},
                        {"comment", ""},
                        {"ui", nlohmann::json::object()}}},
                  }})},
        {"edges", nlohmann::json::array()},
        {"subgraphs", nlohmann::json::array()},
    };
    write_text(
        scenario_path,
        nlohmann::json{
            {"commands",
             nlohmann::json::array({
                 nlohmann::json{{"command", "create_session"}, {"session_id", "document.one"}},
                 nlohmann::json{{"command", "set_graph_json"},
                                {"session_id", "document.one"},
                                {"graph_json", graph}},
                 nlohmann::json{
                     {"command", "apply_graph_patch"},
                     {"session_id", "document.one"},
                     {"expected_revision", 1},
                     {"operations",
                      nlohmann::json::array({nlohmann::json{
                                                 {"kind", "set_node_payload_json"},
                                                 {"node_id", "value"},
                                                 {"payload_json", nlohmann::json{{"value", 9}}},
                                             },
                                             nlohmann::json{
                                                 {"kind", "set_node_metadata"},
                                                 {"node_id", "value"},
                                                 {"metadata",
                                                  {{"position_x", 321.0},
                                                   {"position_y", 123.0},
                                                   {"comment", "studio-position"},
                                                   {"ui", nlohmann::json::object()}}},
                                             }})}},
                 nlohmann::json{{"command", "export_blueprint_document_json"},
                                {"session_id", "document.one"},
                                {"document_path", document_path.string()}},
                 nlohmann::json{{"command", "create_session"}, {"session_id", "document.two"}},
                 nlohmann::json{{"command", "set_blueprint_document_json"},
                                {"session_id", "document.two"},
                                {"document_path", document_path.string()}},
                 nlohmann::json{{"command", "export_blueprint_document_json"},
                                {"session_id", "document.two"}},
             })},
        }
            .dump());

    REQUIRE(invoke_app_host({"scenario", scenario_path.string(), "--workspace",
                             (temp.path / "workspace").string(), "--plugin-store",
                             (temp.path / "store").string(), "--out", result_path.string()},
                            temp.path / "document.stdout", temp.path / "document.stderr") == 0);
    const auto result = parse_json_file(result_path);
    REQUIRE(result.at("ok").get<bool>());
    const auto document_text =
        result.at("commands").at(6).at("blueprint_document_json").get<std::string>();
    const auto document = nlohmann::json::parse(document_text);
    REQUIRE(document.at("revision") == 2);
    REQUIRE(document.at("node_payloads").at("value").at("value") == 9);
    REQUIRE(document.at("graph").at("nodes").at(0).at("metadata").at("position_x") == 321.0);
    REQUIRE(document.at("graph").at("nodes").at(0).at("metadata").at("comment") ==
            "studio-position");
}

TEST_CASE("openocean_app_host exposes typed asset lifecycle commands",
          "[unit][app][host][project][asset][typed]") {
    TempRoot temp;
    const auto workspace = temp.path / "workspace";
    const auto project_root = workspace / "projects/typed";
    const auto create_scenario = temp.path / "typed_create_project.json";
    const auto create_result = temp.path / "typed_create_project_result.json";
    write_text(
        create_scenario,
        nlohmann::json{{"commands", nlohmann::json::array({
                                        nlohmann::json{{"command", "create_project"},
                                                       {"project_root", project_root.string()},
                                                       {"name", "typed"}},
                                    })}}
            .dump());
    REQUIRE(invoke_app_host({"scenario", create_scenario.string(), "--workspace",
                             workspace.string(), "--out", create_result.string()},
                            temp.path / "typed_create.stdout",
                            temp.path / "typed_create.stderr") == 0);
    const auto project_id = parse_json_file(create_result)
                                .at("commands")
                                .at(0)
                                .at("project")
                                .at("project_id")
                                .get<std::string>();
    const std::string asset_id = "44444444-4444-4444-8444-444444444444";
    const nlohmann::json language{
        {"callable",
         {{"kind", "procedure"},
          {"signature_id", "typed.fn"},
          {"version", 1},
          {"parameters", nlohmann::json::array()}}},
        {"state_cells", nlohmann::json::array()},
        {"interface_methods", nlohmann::json::array()},
        {"interface_bindings", nlohmann::json::array()},
    };
    auto updated_language = language;
    updated_language["callable"]["version"] = 2;

    const auto scenario_path = temp.path / "typed_asset_scenario.json";
    const auto result_path = temp.path / "typed_asset_result.json";
    write_text(scenario_path,
               nlohmann::json{
                   {"commands",
                    nlohmann::json::array({
                        nlohmann::json{{"command", "open_project"},
                                       {"project_root", project_root.string()}},
                        nlohmann::json{{"command", "create_blueprint_asset"},
                                       {"project_id", project_id},
                                       {"asset_id", asset_id},
                                       {"asset_type", "function_blueprint"},
                                       {"display_name", "Function"},
                                       {"language", language},
                                       {"expected_sequence", 0}},
                        nlohmann::json{{"command", "get_blueprint_asset"},
                                       {"project_id", project_id},
                                       {"asset_id", asset_id}},
                        nlohmann::json{{"command", "rename_blueprint_asset"},
                                       {"project_id", project_id},
                                       {"asset_id", asset_id},
                                       {"display_name", "Renamed"},
                                       {"relative_path", "Assets/Blueprints/renamed.oobp.json"},
                                       {"expected_revision", 0}},
                        nlohmann::json{{"command", "update_blueprint_language_contract"},
                                       {"project_id", project_id},
                                       {"asset_id", asset_id},
                                       {"language", updated_language},
                                       {"expected_revision", 0}},
                        nlohmann::json{{"command", "delete_blueprint_asset"},
                                       {"project_id", project_id},
                                       {"asset_id", asset_id},
                                       {"expected_revision", 0}},
                        nlohmann::json{{"command", "restore_blueprint_asset"},
                                       {"project_id", project_id},
                                       {"asset_id", asset_id}},
                        nlohmann::json{{"command", "get_blueprint_asset"},
                                       {"project_id", project_id},
                                       {"asset_id", asset_id}},
                        nlohmann::json{{"command", "project_history"}, {"project_id", project_id}},
                    })}}
                   .dump());
    REQUIRE(invoke_app_host({"scenario", scenario_path.string(), "--workspace", workspace.string(),
                             "--out", result_path.string()},
                            temp.path / "typed_asset.stdout",
                            temp.path / "typed_asset.stderr") == 0);
    const auto result = parse_json_file(result_path);
    REQUIRE(result.at("ok").get<bool>());
    REQUIRE(result.at("commands").at(1).at("asset_id") == asset_id);
    REQUIRE(result.at("commands").at(2).at("asset").at("asset_id") == asset_id);
    REQUIRE(result.at("commands").at(7).at("asset").at("display_name") == "Renamed");
    REQUIRE(result.at("commands").at(7).at("asset").at("language").at("callable").at("version") ==
            2);
    REQUIRE(result.at("commands").at(8).at("transactions").size() == 5);
}

TEST_CASE("openocean_app_host scenario drives the Application Facade E2E",
          "[unit][app][host][oob][facade]") {
    TempRoot temp;
    const auto workspace = temp.path / "workspace";
    const auto store = temp.path / "store";
    const auto apkg = build_mock_process_apkg(temp);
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
                             {"plugin_id", "openocean.example.core_chain"},
                             {"plugin_version", "1.0.0"},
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
                             {"trace", "run.ootrace"},
                             {"write_report", true},
                             {"write_trace", true},
                         },
                         nlohmann::json{
                             {"command", "events_since"},
                             {"run_id", "host-run"},
                             {"sequence", 0},
                             {"limit", 2},
                         },
                         nlohmann::json{
                             {"command", "run_status"},
                             {"run_id", "host-run"},
                         },
                         nlohmann::json{
                             {"command", "trace_summary"},
                             {"run_id", "host-run"},
                         },
                         nlohmann::json{
                             {"command", "trace_events"},
                             {"run_id", "host-run"},
                             {"limit", 2},
                             {"channels", nlohmann::json::array({"node"})},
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

    REQUIRE(invoke_app_host({"scenario", scenario_path.string(), "--workspace", workspace.string(),
                             "--plugin-store", store.string(), "--out", result_path.string()},
                            temp.path / "host.stdout", temp.path / "host.stderr") == 0);
    REQUIRE(read_text(temp.path / "host.stderr").empty());

    const auto result = parse_json_file(result_path);
    REQUIRE(result.at("ok").get<bool>());
    REQUIRE(result.at("commands").size() == 12);
    REQUIRE(result.at("commands").at(2).at("payload_bytes").get<std::size_t>() > 0U);
    REQUIRE_FALSE(result.at("commands").at(2).contains("payload_json"));
    REQUIRE(result.at("commands")
                .at(3)
                .at("graph_json")
                .get<std::string>()
                .find("openocean.example.core_chain") != std::string::npos);
    REQUIRE(result.at("commands").at(5).at("result").at("ok").get<bool>());
    REQUIRE(result.at("commands").at(5).at("result").at("trace_path") ==
            (workspace / "run.ootrace").string());
    REQUIRE(result.at("commands").at(5).at("result").at("trace_event_count").get<std::uint64_t>() >=
            4U);
    REQUIRE(result.at("commands").at(6).at("event_count").get<std::size_t>() > 0U);
    REQUIRE(result.at("commands").at(6).at("event_count").get<std::size_t>() <= 2U);
    REQUIRE(result.at("commands").at(6).at("next_sequence") ==
            result.at("commands").at(6).at("events").back().at("sequence"));
    REQUIRE(result.at("commands").at(6).contains("exhausted"));
    const auto& runtime_event = result.at("commands").at(6).at("events").front();
    REQUIRE(runtime_event.contains("outcome_id"));
    REQUIRE(runtime_event.contains("outcome_class"));
    REQUIRE(runtime_event.contains("route_kind"));
    REQUIRE(runtime_event.contains("target_node_id"));
    REQUIRE(runtime_event.contains("target_pin_id"));
    REQUIRE(runtime_event.contains("failure_handled"));
    REQUIRE(result.at("commands").at(7).at("result").at("run_id") == "host-run");
    REQUIRE(result.at("commands").at(8).at("summary").at("event_count").get<std::uint64_t>() >= 4U);
    REQUIRE(result.at("commands").at(9).at("events").size() > 0);
    REQUIRE(result.at("commands").at(9).at("events").size() <= 2);
    for (const auto& event : result.at("commands").at(9).at("events")) {
        REQUIRE(event.at("channel") == "node");
    }
    REQUIRE(result.at("commands").at(9).contains("exhausted"));

    const auto snapshot_path = workspace / "snapshot.json";
    const auto report_path = workspace / "report.html";
    const auto rebuilt_report_path = workspace / "report_rebuilt.html";
    const auto trace_path = workspace / "run.ootrace";
    const auto exported_graph_path = workspace / "exported_graph.json";
    REQUIRE(std::filesystem::is_regular_file(snapshot_path));
    REQUIRE(std::filesystem::is_regular_file(report_path));
    REQUIRE(std::filesystem::is_regular_file(rebuilt_report_path));
    REQUIRE(std::filesystem::is_regular_file(exported_graph_path));
    REQUIRE(std::filesystem::is_regular_file(trace_path));

    const auto snapshot = parse_json_file(snapshot_path);
    REQUIRE(snapshot.at("metadata").at("run_id") == "host-run");
    REQUIRE(snapshot.at("nodes").at(0).at("completed").get<bool>());
    REQUIRE(snapshot.at("nodes").at(0).at("plugin_id") == "openocean.example.core_chain");
    REQUIRE(snapshot.at("attributes").at("trace.path") == trace_path.string());
    REQUIRE(read_text(report_path).find("openocean.example.core_chain") != std::string::npos);
}

TEST_CASE("openocean_app_host exposes the application control command contract",
          "[unit][app][host][contract]") {
    TempRoot temp;
    const auto workspace = temp.path / "workspace";
    const auto scenario_path = temp.path / "control_contract_scenario.json";
    const auto result_path = temp.path / "control_contract_result.json";

    write_text(scenario_path,
               nlohmann::json{
                   {"commands", nlohmann::json::array({
                                    nlohmann::json{{"command", "list_control_commands"}},
                                    nlohmann::json{{"command", "resource_status"}},
                                })},
               }
                   .dump());

    REQUIRE(invoke_app_host({"scenario", scenario_path.string(), "--workspace", workspace.string(),
                             "--out", result_path.string()},
                            temp.path / "contract.stdout", temp.path / "contract.stderr") == 0);
    REQUIRE(read_text(temp.path / "contract.stderr").empty());

    const auto result = parse_json_file(result_path);
    REQUIRE(result.at("ok").get<bool>());
    const auto command = result.at("commands").at(0);
    REQUIRE(command.at("contract_version") == "openocean.app_host.control.v1");
    REQUIRE(command.at("command_count").get<std::size_t>() >= 20U);

    const auto commands_text = command.at("commands").dump();
    REQUIRE(commands_text.find("\"name\":\"create_session\"") != std::string::npos);
    REQUIRE(commands_text.find("\"name\":\"create_value_control_for_socket\"") !=
            std::string::npos);
    REQUIRE(commands_text.find("\"name\":\"start_run\"") != std::string::npos);
    REQUIRE(commands_text.find("\"name\":\"request_pause\"") != std::string::npos);
    REQUIRE(commands_text.find("\"name\":\"events_since\"") != std::string::npos);
    REQUIRE(commands_text.find("\"name\":\"resource_status\"") != std::string::npos);
    REQUIRE(commands_text.find("\"name\":\"shutdown\"") != std::string::npos);
    REQUIRE(commands_text.find("\"required_fields\":[\"session_id\"]") != std::string::npos);
    const auto resources = result.at("commands").at(1);
    REQUIRE(resources.at("quiescent").get<bool>());
    REQUIRE(resources.at("current").at("active_runs") == 0);
}

TEST_CASE("openocean_app_host exports a standalone versioned control contract",
          "[unit][app][host][contract][series-split]") {
    TempRoot temp;
    const auto stdout_path = temp.path / "standalone_contract.stdout";
    const auto stderr_path = temp.path / "standalone_contract.stderr";

    REQUIRE(invoke_app_host({"contract", "--json"}, stdout_path, stderr_path) == 0);
    REQUIRE(read_text(stderr_path).empty());

    const auto contract = parse_json_file(stdout_path);
    REQUIRE(contract.at("format") == "openocean.app_host.control_contract");
    REQUIRE(contract.at("format_version") == 1);
    REQUIRE(contract.at("contract_version") == "openocean.app_host.control.v1");
    REQUIRE(contract.at("framework_version") == "0.0.2-alpha.1");
    REQUIRE_FALSE(contract.at("source_commit").get<std::string>().empty());
    REQUIRE_FALSE(contract.at("build_type").get<std::string>().empty());
    REQUIRE_FALSE(contract.at("target_arch").get<std::string>().empty());
    REQUIRE(contract.at("transport") == "ndjson_stdio");
    REQUIRE(contract.at("commands").is_array());
    REQUIRE(contract.at("command_count") == contract.at("commands").size());
    REQUIRE(contract.at("commands").size() >= 20U);
    const auto policy = [&](std::string_view name) {
        const auto found =
            std::find_if(contract.at("commands").begin(), contract.at("commands").end(),
                         [&](const auto& command) { return command.at("name") == name; });
        REQUIRE(found != contract.at("commands").end());
        return found->at("receipt_policy").template get<std::string>();
    };
    REQUIRE(policy("request_pause") == "volatile");
    REQUIRE(policy("request_cancel") == "volatile");
    REQUIRE(policy("start_run") == "durable");
    REQUIRE(policy("resume_run") == "durable");
    REQUIRE(policy("create_session") == "durable");
    REQUIRE(policy("shutdown") == "durable");
    REQUIRE(policy("run_status") == "none");
}

TEST_CASE("openocean_app_host exposes backend socket commands in scenario mode",
          "[unit][app][host][socket][facade]") {
    TempRoot temp;
    const auto workspace = temp.path / "workspace";
    const auto store = temp.path / "store";
    const auto apkg = build_mock_process_apkg(temp);
    const auto scenario_path = temp.path / "socket_scenario.json";
    const auto result_path = temp.path / "socket_result.json";

    const auto scenario = nlohmann::json{
        {"commands",
         nlohmann::json::array({
             nlohmann::json{{"command", "create_session"}, {"session_id", "socket.host.session"}},
             nlohmann::json{{"command", "install_plugin"}, {"apkg", apkg.string()}},
             nlohmann::json{
                 {"command", "load_installed_sample"},
                 {"session_id", "socket.host.session"},
                 {"plugin_id", "openocean.example.core_chain"},
                 {"plugin_version", "1.0.0"},
                 {"node_id", "sample_node"},
             },
             nlohmann::json{{"command", "list_blueprint_node_templates"}},
             nlohmann::json{
                 {"command", "create_value_control_for_socket"},
                 {"session_id", "socket.host.session"},
                 {"target_node_id", "sample_node"},
                 {"target_pin_id", "input"},
                 {"target_field", "lhs"},
                 {"control_kind", "number"},
                 {"value", 60.0},
             },
             nlohmann::json{
                 {"command", "create_sink_for_socket"},
                 {"session_id", "socket.host.session"},
                 {"source_node_id", "sample_node"},
                 {"source_pin_id", "output"},
                 {"source_field", "result"},
                 {"sink_kind", "save_json"},
                 {"path", "host_core_chain_result.json"},
             },
             nlohmann::json{
                 {"command", "export_graph_json"},
                 {"session_id", "socket.host.session"},
             },
             nlohmann::json{
                 {"command", "validate_graph"},
                 {"session_id", "socket.host.session"},
             },
         })},
    };
    write_text(scenario_path, scenario.dump());

    REQUIRE(invoke_app_host({"scenario", scenario_path.string(), "--workspace", workspace.string(),
                             "--plugin-store", store.string(), "--out", result_path.string()},
                            temp.path / "socket.stdout", temp.path / "socket.stderr") == 0);
    REQUIRE(read_text(temp.path / "socket.stderr").empty());

    const auto result = parse_json_file(result_path);
    REQUIRE(result.at("ok").get<bool>());
    REQUIRE(result.at("commands").size() == 8);
    const auto templates = result.at("commands").at(3);
    REQUIRE(templates.at("template_count").get<std::size_t>() >= 10U);
    const auto& template_items = templates.at("templates");
    const auto plugin_template = std::find_if(
        template_items.begin(), template_items.end(), [](const auto& item) {
            return item.value("plugin_id", "") == "openocean.example.core_chain";
        });
    REQUIRE(plugin_template != template_items.end());
    const auto& sockets = plugin_template->at("sockets");
    REQUIRE(std::any_of(sockets.begin(), sockets.end(), [](const auto& socket) {
        return socket.value("pin_id", "") == "input" &&
               socket.value("field_path", "") == "lhs";
    }));
    REQUIRE(std::any_of(sockets.begin(), sockets.end(), [](const auto& socket) {
        return socket.value("pin_id", "") == "output" &&
               socket.value("field_path", "") == "result";
    }));

    const auto control = result.at("commands").at(4).at("mutation");
    REQUIRE_FALSE(control.at("created_node_id").get<std::string>().empty());
    REQUIRE_FALSE(control.at("created_edge_id").get<std::string>().empty());
    const auto sink = result.at("commands").at(5).at("mutation");
    REQUIRE_FALSE(sink.at("created_node_id").get<std::string>().empty());
    REQUIRE_FALSE(sink.at("created_edge_id").get<std::string>().empty());

    const auto graph_text = result.at("commands").at(6).at("graph_json").get<std::string>();
    REQUIRE(graph_text.find("Builtin.Value.Number") != std::string::npos);
    REQUIRE(graph_text.find("Builtin.Sink.SaveJson") != std::string::npos);
    REQUIRE(graph_text.find("lhs") != std::string::npos);
    REQUIRE(result.at("commands").at(7).at("validation_ok").get<bool>());
}

TEST_CASE("openocean_app_host interactive keeps engine state across NDJSON commands",
          "[unit][app][host][interactive]") {
    TempRoot temp;
    const auto workspace = temp.path / "workspace";
    const auto store = temp.path / "store";
    const auto apkg = build_mock_process_apkg(temp);
    const auto input_path = temp.path / "interactive.ndjson";
    const auto stdout_path = temp.path / "interactive.stdout";
    const auto stderr_path = temp.path / "interactive.stderr";

    std::ostringstream input;
    input << nlohmann::json{{"id", "1"}, {"command", "ping"}}.dump() << "\n";
    input << "{not-json\n";
    input << nlohmann::json{{"id", "2"}, {"command", "unknown_command"}}.dump() << "\n";
    input << nlohmann::json{
        {"id", "3"},
        {"command", "create_session"},
        {"session_id", "interactive.session"},
    }.dump() << "\n";
    input << nlohmann::json{
        {"id", "4"},
        {"command", "install_plugin"},
        {"apkg", apkg.string()},
    }.dump() << "\n";
    input << nlohmann::json{
        {"id", "5"},
        {"command", "load_installed_sample"},
        {"session_id", "interactive.session"},
        {"plugin_id", "openocean.example.core_chain"},
        {"plugin_version", "1.0.0"},
        {"node_id", "sample_node"},
    }.dump() << "\n";
    input << nlohmann::json{
        {"id", "6"},
        {"command", "export_graph_json"},
        {"session_id", "interactive.session"},
    }.dump() << "\n";
    input << nlohmann::json{
        {"id", "7"},
        {"command", "start_run"},
        {"session_id", "interactive.session"},
        {"run_id", "interactive-run"},
        {"workflow_name", "Interactive host smoke"},
        {"snapshot", "interactive_snapshot.json"},
        {"report", "interactive_report.html"},
        {"write_report", true},
    }.dump() << "\n";
    input << nlohmann::json{
        {"id", "8"},
        {"command", "run_status"},
        {"run_id", "interactive-run"},
    }.dump() << "\n";
    input << nlohmann::json{
        {"id", "9"},
        {"command", "events_since"},
        {"run_id", "interactive-run"},
        {"sequence", 0},
    }.dump() << "\n";
    input << nlohmann::json{{"id", "10"}, {"command", "shutdown"}}.dump() << "\n";
    write_text(input_path, input.str());

    REQUIRE(invoke_app_host_with_stdin({"interactive", "--workspace", workspace.string(),
                                        "--plugin-store", store.string()},
                                       input_path, stdout_path, stderr_path) == 0);
    REQUIRE(read_text(stderr_path).empty());
    const auto responses = parse_ndjson_file(stdout_path);
    REQUIRE(responses.size() == 11);
    REQUIRE(responses.at(0).at("id") == "1");
    REQUIRE(responses.at(0).at("ok").get<bool>());
    REQUIRE_FALSE(responses.at(1).at("ok").get<bool>());
    REQUIRE(responses.at(1).at("status").at("code") == "JsonSyntax");
    REQUIRE_FALSE(responses.at(2).at("ok").get<bool>());
    REQUIRE(responses.at(2).at("status").at("code") == "InvalidArgument");
    REQUIRE(responses.at(6)
                .at("result")
                .at("graph_json")
                .get<std::string>()
                .find("openocean.example.core_chain") != std::string::npos);
    REQUIRE(responses.at(7).at("result").at("handle").at("run_id") == "interactive-run");
    REQUIRE(responses.at(8).at("result").at("result").at("run_id") == "interactive-run");
    REQUIRE(responses.at(9).at("result").contains("event_count"));
    REQUIRE(responses.at(10).at("result").at("shutdown").get<bool>());
    REQUIRE(responses.at(10).at("receipt_policy") == "durable");
}

TEST_CASE("openocean_app_host scenario reports structured failures",
          "[unit][app][host][defensive]") {
    TempRoot temp;
    const auto workspace = temp.path / "workspace";
    const auto scenario_path = temp.path / "bad_scenario.json";
    const auto result_path = temp.path / "bad_result.json";

    write_text(scenario_path, R"({"commands":[{"command":"unknown_command"}]})");
    REQUIRE(invoke_app_host({"scenario", scenario_path.string(), "--workspace", workspace.string(),
                             "--out", result_path.string()},
                            temp.path / "bad.stdout", temp.path / "bad.stderr") != 0);
    auto result = parse_json_file(result_path);
    REQUIRE_FALSE(result.at("ok").get<bool>());
    REQUIRE(result.at("failed_index") == 0);
    REQUIRE(result.at("commands").at(0).at("status").at("code") == "InvalidArgument");

    write_text(temp.path / "corrupt.json", "{not-json");
    REQUIRE(
        invoke_app_host({"scenario", (temp.path / "corrupt.json").string(), "--workspace",
                         workspace.string(), "--out", (temp.path / "corrupt_result.json").string()},
                        temp.path / "corrupt.stdout", temp.path / "corrupt.stderr") != 0);
    auto stdout_json = nlohmann::json::parse(read_text(temp.path / "corrupt.stdout"));
    REQUIRE_FALSE(stdout_json.at("ok").get<bool>());

    write_text(temp.path / "parent_file", "not a directory");
    write_text(temp.path / "empty_scenario.json", R"({"commands":[]})");
    REQUIRE(invoke_app_host(
                {"scenario", (temp.path / "empty_scenario.json").string(), "--workspace",
                 workspace.string(), "--out", (temp.path / "parent_file" / "result.json").string()},
                temp.path / "bad_out.stdout", temp.path / "bad_out.stderr") != 0);
    stdout_json = nlohmann::json::parse(read_text(temp.path / "bad_out.stdout"));
    REQUIRE_FALSE(stdout_json.at("ok").get<bool>());
}

TEST_CASE("AppHost structured capabilities and dual fields fail before mutation",
          "[unit][app][host][structured]") {
    TempRoot temp;
    const auto workspace = temp.path / "workspace";
    const auto plugin_store = temp.path / "plugin-store";
    const auto input_path = temp.path / "input.ndjson";
    const auto stdout_path = temp.path / "stdout.ndjson";
    const auto stderr_path = temp.path / "stderr.txt";
    std::ostringstream input;
    input << nlohmann::json{{"id", "1"},
                            {"command", "create_session"},
                            {"session_id", "structured.session"},
                            {"required_capabilities",
                             nlohmann::json::array({"unknown.capability"})}}
                 .dump()
          << '\n';
    input << nlohmann::json{{"id", "2"},
                            {"command", "create_session"},
                            {"session_id", "structured.session"}}
                 .dump()
          << '\n';
    input << nlohmann::json{{"id", "3"},
                            {"command", "set_graph_json"},
                            {"session_id", "structured.session"},
                            {"graph", nlohmann::json::object()},
                            {"graph_json", "{}"}}
                 .dump()
          << '\n';
    input << nlohmann::json{{"id", "4"},
                            {"command", "export_graph_json"},
                            {"session_id", "structured.session"}}
                 .dump()
          << '\n';
    input << R"({"id":"duplicate","command":"probe","command":"create_session"})" << '\n';
    input << nlohmann::json{{"id", "6"}, {"command", "shutdown"}}.dump() << '\n';
    write_text(input_path, input.str());
    REQUIRE(invoke_app_host_with_stdin({"interactive", "--workspace", workspace.string(),
                                        "--plugin-store", plugin_store.string()},
                                       input_path, stdout_path, stderr_path) == 0);
    const auto responses = parse_ndjson_file(stdout_path);
    REQUIRE(responses.size() == 6);
    REQUIRE_FALSE(responses[0].at("ok").get<bool>());
    REQUIRE(responses[1].at("ok").get<bool>());
    REQUIRE_FALSE(responses[2].at("ok").get<bool>());
    REQUIRE(responses[3].at("result").at("graph").at("id") == "structured.session.graph");
    REQUIRE_FALSE(responses[4].at("ok").get<bool>());
    REQUIRE(responses[5].at("result").at("shutdown").get<bool>());
    REQUIRE(responses[5].at("receipt_policy") == "durable");
}
