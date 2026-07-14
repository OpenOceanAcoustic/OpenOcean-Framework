#include "openocean/cli/cli.hpp"
#include "openocean/blueprint/graph.hpp"
#include "openocean/contracts/field_binding.hpp"
#include "openocean/contracts/payload_schema.hpp"
#include "openocean/command/command_runtime.hpp"
#include "openocean/provenance/provenance_writer.hpp"
#include "openocean/plugin/sdk.hpp"
#include "openocean/plugin/runtime_resolver.hpp"

#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>

#include <chrono>
#include <cstdlib>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

using namespace openocean;

namespace {

struct TempRoot {
    TempRoot() {
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        path = std::filesystem::temp_directory_path() /
               ("openocean_cli_test_" + std::to_string(stamp));
        std::filesystem::create_directories(path);
    }

    ~TempRoot() {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
    }

    std::filesystem::path path;
};

void write_text(const std::filesystem::path& path, std::string_view text) {
    std::ofstream file(path, std::ios::binary);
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

int invoke_tool(const std::filesystem::path& executable,
                const std::vector<std::string>& args,
                const std::filesystem::path& stdout_path,
                const std::filesystem::path& stderr_path) {
    REQUIRE(std::filesystem::exists(executable));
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

int invoke_runtime_host(const std::vector<std::string>& args,
                        const std::filesystem::path& stdout_path,
                        const std::filesystem::path& stderr_path) {
    return invoke_tool(OO_RUNTIME_HOST_PATH, args, stdout_path, stderr_path);
}

int invoke_apkg_validator(const std::vector<std::string>& args,
                          const std::filesystem::path& stdout_path,
                          const std::filesystem::path& stderr_path) {
    return invoke_tool(OO_APKG_VALIDATOR_PATH, args, stdout_path, stderr_path);
}

int invoke_cli(const std::vector<std::string>& args, std::string& out, std::string& err) {
    std::vector<const char*> raw_args;
    raw_args.reserve(args.size());
    for (const auto& arg : args) raw_args.push_back(arg.c_str());

    std::ostringstream stdout_stream;
    std::ostringstream stderr_stream;
    const int exit_code = cli::run(static_cast<int>(raw_args.size()),
                                   raw_args.data(),
                                   cli::CliStreams{&stdout_stream, &stderr_stream});
    out = stdout_stream.str();
    err = stderr_stream.str();
    return exit_code;
}

nlohmann::json parse_cli_json(const std::string& text) {
    auto json = nlohmann::json::parse(text, nullptr, false);
    REQUIRE_FALSE(json.is_discarded());
    REQUIRE(json.is_object());
    return json;
}

blueprint::Pin graph_pin(std::string id,
                         blueprint::PinDirection direction,
                         std::string schema_id,
                         std::string type_id) {
    blueprint::Pin pin;
    pin.id = std::move(id);
    pin.display_name = pin.id;
    pin.direction = direction;
    pin.kind = blueprint::PinKind::kData;
    pin.schema_id = std::move(schema_id);
    pin.type_id = std::move(type_id);
    return pin;
}

blueprint::Node graph_node(std::string id, std::string manifest_node_id) {
    blueprint::Node node;
    node.id = std::move(id);
    node.manifest_node_id = std::move(manifest_node_id);
    node.display_name = node.manifest_node_id;
    node.plugin_id = "openocean.cli.test";
    node.contract_version = 1;
    return node;
}

blueprint::Edge graph_edge(std::string id,
                           std::string from_node_id,
                           std::string from_pin_id,
                           std::string to_node_id,
                           std::string to_pin_id) {
    blueprint::Edge edge;
    edge.id = std::move(id);
    edge.from_node_id = std::move(from_node_id);
    edge.from_pin_id = std::move(from_pin_id);
    edge.to_node_id = std::move(to_node_id);
    edge.to_pin_id = std::move(to_pin_id);
    edge.kind = blueprint::EdgeKind::kData;
    return edge;
}

contracts::FieldSchema field(std::string id,
                             contracts::PayloadValueType type,
                             bool required = true) {
    contracts::FieldSchema schema;
    schema.id = std::move(id);
    schema.type = type;
    schema.required = required;
    return schema;
}

contracts::PayloadSchema payload_schema(std::string schema_id,
                                        std::vector<contracts::FieldSchema> fields) {
    contracts::PayloadSchema schema;
    schema.schema_id = std::move(schema_id);
    schema.schema_version = "1.0.0";
    schema.fields = std::move(fields);
    return schema;
}

blueprint::Graph arithmetic_graph() {
    blueprint::Graph graph;
    graph.id = "cli_arithmetic_graph";
    graph.metadata.name = "CLI arithmetic graph";
    graph.metadata.version = 1;

    auto literal = graph_node("literal_pair", "ExampleLiteralPair");
    literal.outputs.push_back(graph_pin("out",
                                        blueprint::PinDirection::kOutput,
                                        "example.arithmetic.sum_request.v1",
                                        "example.arithmetic.SumRequest"));

    auto adder = graph_node("adder", "ExampleAdder");
    adder.inputs.push_back(graph_pin("in",
                                     blueprint::PinDirection::kInput,
                                     "example.arithmetic.sum_request.v1",
                                     "example.arithmetic.SumRequest"));
    adder.outputs.push_back(graph_pin("out",
                                      blueprint::PinDirection::kOutput,
                                      "example.arithmetic.sum_result.v1",
                                      "example.arithmetic.SumResult"));

    REQUIRE(graph.add_node(std::move(literal)));
    REQUIRE(graph.add_node(std::move(adder)));
    REQUIRE(graph.add_edge(graph_edge("e_request", "literal_pair", "out", "adder", "in")));
    return graph;
}

contracts::MappingOperation mapping_op(contracts::MappingOperationKind kind,
                                       std::string argument = {}) {
    contracts::MappingOperation op;
    op.kind = kind;
    op.argument = std::move(argument);
    return op;
}

contracts::FieldBinding upstream_binding(
    std::string target_field,
    std::string source_field_path,
    std::vector<contracts::MappingOperation> operations = {}) {
    contracts::FieldBinding binding;
    binding.target_field = std::move(target_field);
    binding.source = contracts::BindingSource::upstream_field("producer",
                                                              std::move(source_field_path));
    binding.mapping.operations = std::move(operations);
    return binding;
}

contracts::FieldBinding fixed_binding(std::string target_field, std::string value) {
    contracts::FieldBinding binding;
    binding.target_field = std::move(target_field);
    binding.source = contracts::BindingSource::fixed_value(std::move(value));
    return binding;
}

blueprint::Graph mapping_graph() {
    blueprint::Graph graph;
    graph.id = "cli_m16_mapping_graph";
    graph.metadata.name = "CLI M16 mapping graph";
    graph.metadata.version = 1;

    auto producer = graph_node("producer", "PayloadProducer");
    producer.outputs.push_back(graph_pin("out",
                                         blueprint::PinDirection::kOutput,
                                         "vendor.source.v1",
                                         "m13.source"));

    auto consumer = graph_node("consumer", "PayloadConsumer");
    consumer.inputs.push_back(graph_pin("in",
                                        blueprint::PinDirection::kInput,
                                        "vendor.consumer.v1",
                                        "m13.consumer"));

    auto edge = graph_edge("e_payload", "producer", "out", "consumer", "in");
    edge.field_bindings = {
        upstream_binding("selected_channel",
                         "receiver.channels",
                         {
                             mapping_op(contracts::MappingOperationKind::kSelect, "1"),
                             mapping_op(contracts::MappingOperationKind::kScale, "2.0"),
                             mapping_op(contracts::MappingOperationKind::kOffset, "1.0"),
                         }),
        upstream_binding("fallback_threshold",
                         "receiver.missing_threshold",
                         {mapping_op(contracts::MappingOperationKind::kDefaultValue, "12.5")}),
        fixed_binding("fixed_label", "\"static\""),
    };

    REQUIRE(graph.add_node(std::move(producer)));
    REQUIRE(graph.add_node(std::move(consumer)));
    REQUIRE(graph.add_edge(std::move(edge)));
    return graph;
}

std::vector<contracts::PayloadSchema> arithmetic_schemas() {
    return {
        payload_schema("example.arithmetic.sum_request.v1", {
            field("lhs", contracts::PayloadValueType::kInt64),
            field("rhs", contracts::PayloadValueType::kInt64),
        }),
        payload_schema("example.arithmetic.sum_result.v1", {
            field("sum", contracts::PayloadValueType::kInt64),
        }),
    };
}

void write_schema_files(const std::filesystem::path& root,
                        const std::vector<contracts::PayloadSchema>& schemas,
                        std::vector<std::filesystem::path>& paths) {
    for (std::size_t i = 0; i < schemas.size(); ++i) {
        auto path = root / ("schema_" + std::to_string(i) + ".json");
        write_text(path, schemas[i].to_json());
        paths.push_back(std::move(path));
    }
}

std::vector<std::string> schema_args(const std::vector<std::filesystem::path>& paths) {
    std::vector<std::string> args;
    for (const auto& path : paths) {
        args.push_back("--payload-schema");
        args.push_back(path.string());
    }
    return args;
}

const provenance::NodeExecutionRecord* find_node(const provenance::RunSnapshot& snapshot,
                                                 std::string_view node_id) {
    for (const auto& node : snapshot.nodes) {
        if (node.node_id == node_id) return &node;
    }
    return nullptr;
}

}  // namespace

TEST_CASE("openocean_cli: usage errors return a non-zero usage code",
          "[unit][cli][m18][defensive]") {
    std::string out;
    std::string err;

    REQUIRE(invoke_cli({"openocean_cli"}, out, err) != 0);
    REQUIRE(err.find("missing command") != std::string::npos);
    REQUIRE(err.find("Usage:") != std::string::npos);

    REQUIRE(invoke_cli({"openocean_cli", "unknown"}, out, err) != 0);
    REQUIRE(err.find("unknown command") != std::string::npos);
}

TEST_CASE("openocean_cli: defensive parser and file failures are explicit",
          "[unit][cli][m18][defensive]") {
    TempRoot temp;
    const auto graph_path = temp.path / "graph.json";
    const auto bad_graph_path = temp.path / "bad_graph.json";
    const auto bad_schema_path = temp.path / "bad_schema.json";
    const auto snapshot_path = temp.path / "snapshot.json";
    const auto parent_file = temp.path / "parent_file";
    const auto output_dir = temp.path / "output_dir";
    const auto large_graph_path = temp.path / "large_graph.json";
    write_text(graph_path, arithmetic_graph().to_json());
    write_text(bad_graph_path, "{not-json");
    write_text(bad_schema_path, "{not-json");
    write_text(parent_file, "not a directory");
    std::filesystem::create_directories(output_dir);
    {
        std::ofstream large_file(large_graph_path, std::ios::binary);
        REQUIRE(large_file.is_open());
        large_file.seekp((17 * 1024 * 1024) + 1);
        large_file.put('x');
    }

    provenance::RunSnapshot snapshot;
    snapshot.metadata.run_id = "report-run";
    snapshot.metadata.graph_id = "graph";
    snapshot.metadata.plan_id = "plan";
    snapshot.metadata.workflow_name = "report workflow";
    snapshot.metadata.outcome = provenance::RunOutcome::kSucceeded;
    provenance::ProvenanceWriter writer;
    REQUIRE(writer.write_json(snapshot, snapshot_path).ok());

    std::string out;
    std::string err;

    REQUIRE(invoke_cli({"openocean_cli", "--help"}, out, err) == 0);
    REQUIRE(out.find("Usage:") != std::string::npos);

    REQUIRE(invoke_cli({"openocean_cli", "validate", "--help"}, out, err) == 0);
    REQUIRE(out.find("validate <graph.json>") != std::string::npos);

    REQUIRE(invoke_cli({"openocean_cli", "validate"}, out, err) != 0);
    REQUIRE(err.find("missing input path") != std::string::npos);

    REQUIRE(invoke_cli({"openocean_cli", "run", graph_path.string()}, out, err) != 0);
    REQUIRE(err.find("run requires --snapshot") != std::string::npos);

    REQUIRE(invoke_cli({"openocean_cli", "report", snapshot_path.string()}, out, err) != 0);
    REQUIRE(err.find("report requires --html") != std::string::npos);

    REQUIRE(invoke_cli({"openocean_cli",
                        "validate",
                        graph_path.string(),
                        "--payload-schema"}, out, err) != 0);
    REQUIRE(err.find("option requires a value") != std::string::npos);

    REQUIRE(invoke_cli({"openocean_cli",
                        "validate",
                        graph_path.string(),
                        "--snapshot",
                        "snapshot.json"}, out, err) != 0);
    REQUIRE(err.find("--snapshot is only valid for run") != std::string::npos);

    REQUIRE(invoke_cli({"openocean_cli",
                        "validate",
                        graph_path.string(),
                        "--html",
                        "report.html"}, out, err) != 0);
    REQUIRE(err.find("--html is only valid for report") != std::string::npos);

    REQUIRE(invoke_cli({"openocean_cli",
                        "validate",
                        graph_path.string(),
                        "--cache-root",
                        "cache"}, out, err) != 0);
    REQUIRE(err.find("--cache-root is only valid for run") != std::string::npos);

    REQUIRE(invoke_cli({"openocean_cli",
                        "validate",
                        graph_path.string(),
                        "--run-id",
                        "run"}, out, err) != 0);
    REQUIRE(err.find("--run-id is only valid for run") != std::string::npos);

    REQUIRE(invoke_cli({"openocean_cli",
                        "validate",
                        graph_path.string(),
                        "--workflow-name",
                        "workflow"}, out, err) != 0);
    REQUIRE(err.find("--workflow-name is only valid for run") != std::string::npos);

    REQUIRE(invoke_cli({"openocean_cli",
                        "report",
                        snapshot_path.string(),
                        "--payload-schema",
                        graph_path.string(),
                        "--html",
                        "report.html"}, out, err) != 0);
    REQUIRE(err.find("--payload-schema is not valid for report") != std::string::npos);

    REQUIRE(invoke_cli({"openocean_cli",
                        "report",
                        snapshot_path.string(),
                        "--enable-example-executors",
                        "--html",
                        "report.html"}, out, err) != 0);
    REQUIRE(err.find("--enable-example-executors is not valid for report") != std::string::npos);

    REQUIRE(invoke_cli({"openocean_cli", "validate", graph_path.string(), "--unknown"}, out, err) != 0);
    REQUIRE(err.find("unknown option") != std::string::npos);

    REQUIRE(invoke_cli({"openocean_cli", "validate", graph_path.string(), "extra"}, out, err) != 0);
    REQUIRE(err.find("unexpected positional argument") != std::string::npos);

    REQUIRE(invoke_cli({"openocean_cli", "validate", (temp.path / "missing.json").string()}, out, err) != 0);
    REQUIRE(parse_cli_json(out).at("status").at("code").get<std::string>() == "FileNotFound");

    REQUIRE(invoke_cli({"openocean_cli", "validate", temp.path.string()}, out, err) != 0);
    REQUIRE(parse_cli_json(out).at("status").at("code").get<std::string>() == "InvalidArgument");

    REQUIRE(invoke_cli({"openocean_cli", "validate", bad_graph_path.string()}, out, err) != 0);
    REQUIRE(parse_cli_json(out).at("status").at("code").get<std::string>() == "JsonSyntax");

    REQUIRE(invoke_cli({"openocean_cli",
                        "validate",
                        graph_path.string(),
                        "--payload-schema",
                        bad_schema_path.string()}, out, err) != 0);
    REQUIRE(parse_cli_json(out).at("status").at("code").get<std::string>() == "ParseError");

    REQUIRE(invoke_cli({"openocean_cli", "validate", large_graph_path.string()}, out, err) != 0);
    REQUIRE(parse_cli_json(out).at("status").at("code").get<std::string>() == "ResourceExhausted");

    auto directory_output = output_dir.string();
    directory_output.push_back('\\');
    REQUIRE(invoke_cli({"openocean_cli",
                        "report",
                        snapshot_path.string(),
                        "--html",
                        directory_output}, out, err) != 0);
    REQUIRE(parse_cli_json(out).at("status").at("code").get<std::string>() == "InvalidArgument");

    REQUIRE(invoke_cli({"openocean_cli",
                        "report",
                        snapshot_path.string(),
                        "--html",
                        (temp.path / "missing_parent" / "report.html").string()}, out, err) != 0);
    REQUIRE(parse_cli_json(out).at("status").at("code").get<std::string>() == "FileNotFound");

    REQUIRE(invoke_cli({"openocean_cli",
                        "report",
                        snapshot_path.string(),
                        "--html",
                        (parent_file / "report.html").string()}, out, err) != 0);
    REQUIRE(parse_cli_json(out).at("status").at("code").get<std::string>() == "InvalidArgument");
}

TEST_CASE("openocean_cli validate: compiles a graph through Runner",
          "[unit][cli][m18][runner]") {
    TempRoot temp;
    const auto graph_path = temp.path / "graph.json";
    write_text(graph_path, arithmetic_graph().to_json());

    std::vector<std::filesystem::path> schema_paths;
    write_schema_files(temp.path, arithmetic_schemas(), schema_paths);

    std::vector<std::string> args = {"openocean_cli", "validate", graph_path.string()};
    auto extra = schema_args(schema_paths);
    args.insert(args.end(), extra.begin(), extra.end());

    std::string out;
    std::string err;
    REQUIRE(invoke_cli(args, out, err) == 0);
    REQUIRE(err.empty());

    const auto json = parse_cli_json(out);
    REQUIRE(json.at("ok").get<bool>());
    REQUIRE(json.at("stage").get<std::string>() == "complete");
    REQUIRE(json.at("status").get<std::string>() == "succeeded");
    REQUIRE(json.at("plan").at("node_count").get<std::size_t>() == 2);
}

TEST_CASE("openocean_cli validate: invalid graph emits compiler diagnostics",
          "[unit][cli][m18][defensive]") {
    TempRoot temp;
    auto graph = arithmetic_graph();
    graph.edges[0].to_node_id = "missing";
    const auto graph_path = temp.path / "bad_graph.json";
    write_text(graph_path, graph.to_json());

    std::string out;
    std::string err;
    REQUIRE(invoke_cli({"openocean_cli", "validate", graph_path.string()}, out, err) != 0);

    const auto json = parse_cli_json(out);
    REQUIRE_FALSE(json.at("ok").get<bool>());
    REQUIRE(json.at("diagnostics").dump().find("OO-BLUEPRINT-EDGE-004") != std::string::npos);
}

TEST_CASE("openocean_cli run and report: writes snapshot and offline HTML",
          "[unit][cli][m18][runner][report]") {
    TempRoot temp;
    const auto graph_path = temp.path / "graph.json";
    const auto snapshot_path = temp.path / "snapshot.json";
    const auto cache_root = temp.path / "cache";
    const auto html_path = temp.path / "report.html";
    write_text(graph_path, arithmetic_graph().to_json());

    std::string out;
    std::string err;
    REQUIRE(invoke_cli({"openocean_cli",
                        "run",
                        graph_path.string(),
                        "--snapshot",
                        snapshot_path.string(),
                        "--cache-root",
                        cache_root.string(),
                        "--run-id",
                        "cli-run-1",
                        "--workflow-name",
                        "CLI explicit workflow",
                        "--enable-example-executors"}, out, err) == 0);
    REQUIRE(err.empty());

    auto run_json = parse_cli_json(out);
    REQUIRE(run_json.at("ok").get<bool>());
    REQUIRE(std::filesystem::is_regular_file(snapshot_path));

    provenance::ProvenanceWriter writer;
    auto snapshot = writer.read_json(snapshot_path);
    REQUIRE(snapshot.ok());
    REQUIRE(snapshot.value().metadata.run_id == "cli-run-1");
    REQUIRE(snapshot.value().metadata.workflow_name == "CLI explicit workflow");

    REQUIRE(invoke_cli({"openocean_cli",
                        "report",
                        snapshot_path.string(),
                        "--html",
                        html_path.string()}, out, err) == 0);
    REQUIRE(err.empty());
    REQUIRE(std::filesystem::is_regular_file(html_path));

    std::ifstream html_file(html_path, std::ios::binary);
    REQUIRE(html_file.is_open());
    std::stringstream html_buffer;
    html_buffer << html_file.rdbuf();
    const auto html = html_buffer.str();
    REQUIRE(html.find("cli-run-1") != std::string::npos);
    REQUIRE(html.find("OpenOcean RunSnapshot Report") != std::string::npos);
}

TEST_CASE("openocean_cli run: workflow name falls back to graph id when metadata is unnamed",
          "[unit][cli][m18][runner]") {
    TempRoot temp;
    auto graph = arithmetic_graph();
    graph.metadata.name.clear();
    const auto graph_path = temp.path / "graph_without_name.json";
    const auto snapshot_path = temp.path / "snapshot_without_name.json";
    write_text(graph_path, graph.to_json());

    std::string out;
    std::string err;
    REQUIRE(invoke_cli({"openocean_cli",
                        "run",
                        graph_path.string(),
                        "--snapshot",
                        snapshot_path.string(),
                        "--enable-example-executors"}, out, err) == 0);
    REQUIRE(err.empty());

    provenance::ProvenanceWriter writer;
    auto snapshot = writer.read_json(snapshot_path);
    REQUIRE(snapshot.ok());
    REQUIRE(snapshot.value().metadata.workflow_name == "cli_arithmetic_graph");

    graph.id.clear();
    const auto invalid_graph_path = temp.path / "graph_without_id_or_name.json";
    write_text(invalid_graph_path, graph.to_json());
    REQUIRE(invoke_cli({"openocean_cli",
                        "validate",
                        invalid_graph_path.string()}, out, err) != 0);
    REQUIRE(parse_cli_json(out).at("ok").get<bool>() == false);
}

TEST_CASE("openocean_cli run: unknown executors fail without fake success",
          "[unit][cli][m18][defensive]") {
    TempRoot temp;
    const auto graph_path = temp.path / "graph.json";
    const auto snapshot_path = temp.path / "snapshot.json";
    write_text(graph_path, arithmetic_graph().to_json());

    std::string out;
    std::string err;
    REQUIRE(invoke_cli({"openocean_cli",
                        "run",
                        graph_path.string(),
                        "--snapshot",
                        snapshot_path.string()}, out, err) != 0);

    const auto json = parse_cli_json(out);
    REQUIRE_FALSE(json.at("ok").get<bool>());
    REQUIRE(json.at("stage").get<std::string>() == "runtime");
    REQUIRE(json.at("diagnostics").dump().find("OO-RUNTIME-EXECUTOR-001") != std::string::npos);
}

TEST_CASE("openocean_cli run: M16 edge mapping reaches RunSnapshot provenance",
          "[unit][cli][m18][m16][provenance]") {
    TempRoot temp;
    const auto graph_path = temp.path / "mapping_graph.json";
    const auto snapshot_path = temp.path / "mapping_snapshot.json";
    write_text(graph_path, mapping_graph().to_json());

    std::string out;
    std::string err;
    REQUIRE(invoke_cli({"openocean_cli",
                        "run",
                        graph_path.string(),
                        "--snapshot",
                        snapshot_path.string(),
                        "--enable-example-executors"}, out, err) == 0);
    REQUIRE(err.empty());

    provenance::ProvenanceWriter writer;
    auto snapshot = writer.read_json(snapshot_path);
    REQUIRE(snapshot.ok());
    const auto* consumer = find_node(snapshot.value(), "consumer");
    REQUIRE(consumer != nullptr);
    REQUIRE(consumer->attributes.at("connection.e_payload.resolution") == "declarative_mapping");
    REQUIRE(consumer->attributes.at("connection.e_payload.materialized") == "true");
    REQUIRE(consumer->attributes.at("connection.e_payload.field_bindings.0.mapping.0.kind") == "select");
    REQUIRE(consumer->attributes.at("connection.e_payload.field_bindings.0.mapping.1.kind") == "scale");
}

TEST_CASE("openocean_cli report: bad snapshot returns structured failure",
          "[unit][cli][m18][report][defensive]") {
    TempRoot temp;
    const auto bad_snapshot = temp.path / "bad_snapshot.json";
    const auto html_path = temp.path / "report.html";
    write_text(bad_snapshot, "{not-json");

    std::string out;
    std::string err;
    REQUIRE(invoke_cli({"openocean_cli",
                        "report",
                        bad_snapshot.string(),
                        "--html",
                        html_path.string()}, out, err) != 0);

    const auto json = parse_cli_json(out);
    REQUIRE_FALSE(json.at("ok").get<bool>());
    REQUIRE(err.find("RunSnapshot") != std::string::npos);
    REQUIRE_FALSE(std::filesystem::exists(html_path));
}

TEST_CASE("openocean_runtime_host: probes an installed plugin store registry",
          "[unit][cli][runtime_host][plugin]") {
    TempRoot temp;
    const auto store_root = temp.path / "store";
    const auto stdout_path = temp.path / "runtime_host.stdout";
    const auto stderr_path = temp.path / "runtime_host.stderr";
    REQUIRE(std::filesystem::create_directories(store_root));
    write_text(store_root / "registry.json",
               R"({"format":"openocean.plugin_store.v1","packages":[{"plugin_id":"example.sum","plugin_version":"1.0.0","abi_version":"abi1","package_digest":"sha256:abc","install_root":"plugins/example.sum/1.0.0"}]})");

    REQUIRE(invoke_runtime_host({"probe", "--store", store_root.string()},
                                stdout_path,
                                stderr_path) == 0);
    REQUIRE(read_text(stderr_path).empty());
    const auto output = nlohmann::json::parse(read_text(stdout_path));
    REQUIRE(output.at("runtime") == "openocean_runtime_host");
    REQUIRE(output.at("package_count") == 1);
    REQUIRE(output.at("packages").at(0).at("plugin_id") == "example.sum");
    REQUIRE(output.at("packages").at(0).at("plugin_version") == "1.0.0");

    const auto missing_stdout = temp.path / "missing.stdout";
    const auto missing_stderr = temp.path / "missing.stderr";
    REQUIRE(invoke_runtime_host({"probe", "--store", (temp.path / "missing_store").string()},
                                missing_stdout,
                                missing_stderr) != 0);
    const auto missing_error = read_text(missing_stderr);
    REQUIRE(missing_error.find("file does not exist") != std::string::npos);
    REQUIRE(missing_error.find("registry.json") != std::string::npos);
}

TEST_CASE("openocean_apkg_validator: validates CoreChain SDK package facts",
          "[unit][cli][apkg][validator][core-chain]") {
    TempRoot temp;
    const auto apkg_path = temp.path / "core_chain.apkg";
    const auto result_path = temp.path / "validator_result.json";
    const auto worker_path = std::filesystem::path(OO_PROCESS_POOL_MOCK_WORKER_PATH);

    auto stdout_path = temp.path / "builder.stdout";
    auto stderr_path = temp.path / "builder.stderr";
    REQUIRE(invoke_tool(OO_PLUGIN_BUILDER_PATH,
                        {"core-chain",
                         "--output", apkg_path.string(),
                         "--worker", worker_path.string()},
                        stdout_path,
                        stderr_path) == 0);
    REQUIRE(std::filesystem::is_directory(apkg_path));

    stdout_path = temp.path / "validator.stdout";
    stderr_path = temp.path / "validator.stderr";
    REQUIRE(invoke_apkg_validator({"validate",
                                   apkg_path.string(),
                                   "--json", result_path.string()},
                                  stdout_path,
                                  stderr_path) == 0);
    REQUIRE(read_text(stderr_path).empty());
    REQUIRE(std::filesystem::is_regular_file(result_path));

    const auto output = nlohmann::json::parse(read_text(stdout_path));
    const auto result = nlohmann::json::parse(read_text(result_path));
    REQUIRE(output == result);
    REQUIRE(result.at("ok").get<bool>());
    REQUIRE(result.at("tool") == "openocean_apkg_validator");
    REQUIRE(result.at("plugin_id") == "openocean.example.core_chain");
    REQUIRE(result.at("plugin_version") == "1.0.0");
    REQUIRE(result.at("abi_version") == "openocean.process.abi.v1");
    REQUIRE(result.at("package_digest").get<std::string>().find("xxh256:") == 0);
    REQUIRE(result.at("facts").at("stable_abi_version") == "openocean.stable_abi.v1");
    REQUIRE(result.at("facts").at("payload_encoding") == "openocean.stable_payload.v1");
    REQUIRE(result.at("facts").at("interface_count").get<std::size_t>() == 2);
    REQUIRE(result.at("facts").at("has_process_stub").get<bool>());
    REQUIRE(result.at("facts").at("has_runtime_binary").get<bool>());
    REQUIRE(result.at("facts").at("has_editor_yaml").get<bool>());
    REQUIRE(result.at("facts").at("has_test_payload").get<bool>());
    REQUIRE(result.at("facts").at("has_sdk_log").get<bool>());

    for (const auto& check : result.at("checks")) {
        REQUIRE(check.at("passed").get<bool>());
    }

    const auto health_root = temp.path / "validator_health";
    stdout_path = temp.path / "validator_health.stdout";
    stderr_path = temp.path / "validator_health.stderr";
    REQUIRE(invoke_apkg_validator({"validate",
                                   apkg_path.string(),
                                   "--profile", "health",
                                   "--isolation-root", health_root.string()},
                                  stdout_path,
                                  stderr_path) == 0);
    const auto health = nlohmann::json::parse(read_text(stdout_path));
    REQUIRE(health.at("profile") == "health");
    REQUIRE(health.at("resources").at("quiescent").get<bool>());
    REQUIRE(health.at("cleanup").at("succeeded").get<bool>());
    REQUIRE_FALSE(std::filesystem::exists(health_root));

    stdout_path = temp.path / "missing_validator.stdout";
    stderr_path = temp.path / "missing_validator.stderr";
    REQUIRE(invoke_apkg_validator({"validate", (temp.path / "missing.apkg").string()},
                                  stdout_path,
                                  stderr_path) != 0);
    const auto failure = nlohmann::json::parse(read_text(stdout_path));
    REQUIRE_FALSE(failure.at("ok").get<bool>());
    REQUIRE(failure.at("status").at("code") == "FileNotFound");
}

TEST_CASE("openocean_plugin_builder builds compressed APKG from canonical spec",
          "[unit][cli][plugin-builder][package-spec]") {
    TempRoot temp;
    auto package = plugin::build_core_chain_process_worker_package(
        OO_PROCESS_POOL_MOCK_WORKER_PATH);
    plugin::PluginPackageSpec spec;
    spec.plugin = std::move(package);
    spec.execution.kind = plugin::PackageExecutionKind::kNativeWorker;
    spec.execution.entrypoint = "runtime/oo_process_pool_mock_worker.exe";
    spec.execution.source_executable = OO_PROCESS_POOL_MOCK_WORKER_PATH;
    spec.nodes.push_back(plugin::PackageNodeContract{
        std::string(plugin::kCoreChainNodeId),
        plugin::PluginNodeRole::kAlgorithm,
        std::nullopt});
    const auto spec_path = temp.path / "plugin-package-spec.json";
    write_text(spec_path, plugin::plugin_package_spec_to_json(spec).dump());
    const auto archive_path = temp.path / "core-chain.apkg";
    const auto stdout_path = temp.path / "builder-spec.stdout";
    const auto stderr_path = temp.path / "builder-spec.stderr";

    REQUIRE(invoke_tool(OO_PLUGIN_BUILDER_PATH,
                        {"build", "--spec", spec_path.string(),
                         "--output", archive_path.string()},
                        stdout_path,
                        stderr_path) == 0);
    REQUIRE(std::filesystem::is_regular_file(archive_path));
    auto inspected = plugin::inspect_apkg_package(archive_path);
    REQUIRE(inspected.ok());
    REQUIRE(std::any_of(inspected.value().files.begin(), inspected.value().files.end(),
                        [](const auto& file) {
                            return file.relative_path == "package-spec.json";
                        }));
}

TEST_CASE("openocean_plugin_builder packages a declarative generic CLI executable",
          "[unit][cli][plugin-builder][generic-cli]") {
    TempRoot temp;
    auto package = plugin::build_arithmetic_example_plugin_package();
    plugin::PluginPackageSpec spec;
    spec.plugin = package;
    spec.execution.kind = plugin::PackageExecutionKind::kGenericCli;
    spec.execution.entrypoint = "runtime/oo_command_mock_tool.exe";
    spec.execution.source_executable = OO_COMMAND_MOCK_TOOL_PATH;
    spec.execution.cli.argv_template = {"success", "{input}", "{output}"};
    spec.execution.cli.output_file_field = "output.json";
    spec.nodes.push_back(plugin::PackageNodeContract{
        package.spec.nodes.front().id, plugin::PluginNodeRole::kAlgorithm, std::nullopt});
    const auto spec_path = temp.path / "generic-cli-spec.json";
    write_text(spec_path, plugin::plugin_package_spec_to_json(spec).dump());
    const auto archive = temp.path / "generic-cli.apkg";

    REQUIRE(invoke_tool(OO_PLUGIN_BUILDER_PATH,
                        {"build", "--spec", spec_path.string(), "--output", archive.string()},
                        temp.path / "generic.stdout", temp.path / "generic.stderr") == 0);
    auto inspected = plugin::inspect_apkg_package(archive);
    REQUIRE(inspected.ok());
    CHECK(std::any_of(inspected.value().files.begin(), inspected.value().files.end(),
        [](const auto& file) {
            return file.relative_path.generic_string().starts_with("stubs/command/");
        }));
    CHECK(std::any_of(inspected.value().files.begin(), inspected.value().files.end(),
        [](const auto& file) {
            return file.relative_path == "runtime/oo_command_mock_tool.exe";
        }));
    plugin::PluginInstallOptions install;
    install.plugin_store_root = temp.path / "plugin_store";
    REQUIRE(plugin::install_apkg_package(archive, install).ok());
    plugin::RuntimeResolveOptions resolve;
    resolve.plugin_store_root = install.plugin_store_root;
    resolve.plugin_id = package.spec.plugin_id;
    resolve.plugin_version = package.spec.version;
    resolve.process_root = temp.path / "command_runs";
    auto runtime = plugin::resolve_command_runtime(resolve);
    REQUIRE(runtime.ok());
    command::CommandRuntime command_runtime;
    const auto input = std::string{"{\"value\":4}"};
    auto output = command_runtime.run(runtime.value().spec,
        command::DataPayload(input.begin(), input.end()));
    REQUIRE(output.ok());
    CHECK(nlohmann::json::parse(std::string(output.output_payload.begin(),
                                            output.output_payload.end()))
              .at("echo").at("value") == 4);
}

TEST_CASE("openocean_runtime_host: runs installed OOB Bellhop sample through Runner",
          "[unit][cli][runtime_host][oob][bellhop]") {
    const std::filesystem::path bellhop_worker = OO_BELLHOP_WORKER_CANDIDATE;
    if (!std::filesystem::is_regular_file(bellhop_worker)) {
        SKIP("OpenOcean-Bellhop worker is not available; build OpenOceanBellhopWorker.exe to enable the OOB E2E gate.");
    }

    TempRoot temp;
    const auto apkg_path = temp.path / "bellhop.apkg";
    const auto store_root = temp.path / "plugin_store";
    const auto snapshot_path = temp.path / "snapshot.json";
    const auto report_path = temp.path / "report.html";

    auto stdout_path = temp.path / "builder.stdout";
    auto stderr_path = temp.path / "builder.stderr";
    REQUIRE(invoke_tool(OO_PLUGIN_BUILDER_PATH,
                        {"bellhop",
                         "--output", apkg_path.string(),
                         "--worker", bellhop_worker.string()},
                        stdout_path,
                        stderr_path) == 0);
    REQUIRE(std::filesystem::is_directory(apkg_path));

    stdout_path = temp.path / "inspect.stdout";
    stderr_path = temp.path / "inspect.stderr";
    REQUIRE(invoke_tool(OO_PLUGIN_BUILDER_PATH,
                        {"inspect", apkg_path.string()},
                        stdout_path,
                        stderr_path) == 0);
    REQUIRE(read_text(stdout_path).find("openocean.acoustic.bellhop2d@0.1.0") !=
            std::string::npos);

    stdout_path = temp.path / "installer.stdout";
    stderr_path = temp.path / "installer.stderr";
    REQUIRE(invoke_tool(OO_PLUGIN_INSTALLER_PATH,
                        {"install", apkg_path.string(), "--store", store_root.string()},
                        stdout_path,
                        stderr_path) == 0);
    REQUIRE(std::filesystem::is_regular_file(store_root / "registry.json"));

    stdout_path = temp.path / "run_sample.stdout";
    stderr_path = temp.path / "run_sample.stderr";
    REQUIRE(invoke_runtime_host({"run-sample",
                                 "--store", store_root.string(),
                                 "--plugin", "openocean.acoustic.bellhop2d",
                                 "--snapshot", snapshot_path.string(),
                                 "--report", report_path.string(),
                                 "--run-id", "oob-test-run"},
                                stdout_path,
                                stderr_path) == 0);
    REQUIRE(read_text(stderr_path).empty());

    const auto output = nlohmann::json::parse(read_text(stdout_path));
    REQUIRE(output.at("ok").get<bool>());
    REQUIRE(output.at("stage") == "complete");
    REQUIRE(output.at("status") == "succeeded");
    REQUIRE(output.at("plugin_id") == "openocean.acoustic.bellhop2d");
    REQUIRE(output.at("plugin_version") == "0.1.0");
    REQUIRE(std::filesystem::is_regular_file(snapshot_path));
    REQUIRE(std::filesystem::is_regular_file(report_path));

    const auto snapshot = nlohmann::json::parse(read_text(snapshot_path));
    REQUIRE(snapshot.at("metadata").at("run_id") == "oob-test-run");
    REQUIRE(snapshot.at("nodes").size() == 1);
    const auto& node = snapshot.at("nodes").at(0);
    REQUIRE(node.at("node_id") == "sample_node");
    REQUIRE(node.at("completed").get<bool>());
    REQUIRE_FALSE(node.at("failed").get<bool>());
    REQUIRE(node.at("plugin_id") == "openocean.acoustic.bellhop2d");
    const auto& attributes = node.at("attributes");
    REQUIRE(attributes.at("process.worker.plugin_id") == "openocean.acoustic.bellhop2d");
    REQUIRE(attributes.at("process.worker.plugin_version") == "0.1.0");
    REQUIRE(attributes.at("process.worker.abi_version") == "openocean.process.abi.v1");
    REQUIRE(attributes.at("process.worker.protocol") == "openocean.process_worker.v2");
    REQUIRE(attributes.at("process.worker.executable_digest").get<std::string>().find("xxh256:") == 0);
    REQUIRE(attributes.at("stable_abi.version") == "openocean.stable_abi.v1");
    REQUIRE(attributes.at("stable_abi.encoding") == "openocean.stable_payload.v1");
    REQUIRE(attributes.at("stable_abi.schema_id") == "openocean.bellhop2d.run_request.v1");
    REQUIRE(attributes.at("package.digest").get<std::string>().find("xxh256:") == 0);
    REQUIRE(attributes.at("sdk.log.enabled") == "true");
    REQUIRE(attributes.at("sdk.log.minimum_level") == "debug");
    REQUIRE(attributes.at("sdk.log.relative_log_path") == "logs/openocean_sdk.log");
    REQUIRE(attributes.at("sdk.log.max_bytes_per_run") == "131072");

    const auto html = read_text(report_path);
    REQUIRE(html.find("OpenOcean RunSnapshot Report") != std::string::npos);
    REQUIRE(html.find("sample_node") != std::string::npos);
    REQUIRE(html.find("openocean.acoustic.bellhop2d") != std::string::npos);

    stdout_path = temp.path / "missing_store.stdout";
    stderr_path = temp.path / "missing_store.stderr";
    REQUIRE(invoke_runtime_host({"run-sample",
                                 "--store", (temp.path / "missing_store").string(),
                                 "--plugin", "openocean.acoustic.bellhop2d",
                                 "--snapshot", (temp.path / "missing_snapshot.json").string()},
                                stdout_path,
                                stderr_path) != 0);
    auto failure = nlohmann::json::parse(read_text(stdout_path));
    REQUIRE_FALSE(failure.at("ok").get<bool>());
    REQUIRE(failure.at("status").at("code") == "FileNotFound");

    const auto empty_store = temp.path / "empty_store";
    REQUIRE(std::filesystem::create_directories(empty_store));
    write_text(empty_store / "registry.json",
               R"({"format":"openocean.plugin_store.v1","packages":[]})");
    stdout_path = temp.path / "missing_plugin.stdout";
    stderr_path = temp.path / "missing_plugin.stderr";
    REQUIRE(invoke_runtime_host({"run-sample",
                                 "--store", empty_store.string(),
                                 "--plugin", "openocean.acoustic.bellhop2d",
                                 "--snapshot", (temp.path / "missing_plugin_snapshot.json").string()},
                                stdout_path,
                                stderr_path) != 0);
    failure = nlohmann::json::parse(read_text(stdout_path));
    REQUIRE_FALSE(failure.at("ok").get<bool>());
    REQUIRE(failure.at("status").at("code") == "PluginNotFound");
}
