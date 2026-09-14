#include "openocean/cli/cli.hpp"

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <nlohmann/json.hpp>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include "openocean/api/runner.hpp"
#include "openocean/blueprint/graph.hpp"
#include "openocean/contracts/payload_schema.hpp"
#include "openocean/diagnostics/severity.hpp"
#include "openocean/io/json.hpp"
#include "openocean/provenance/provenance_writer.hpp"
#include "openocean/report/html_report.hpp"
#include "openocean/resource/atomic_file_writer.hpp"
#include "openocean/version.hpp"

namespace openocean {
namespace cli {

namespace {

constexpr int kExitOk = 0;
constexpr int kExitFailure = 1;
constexpr int kExitUsage = 64;
constexpr std::uintmax_t kMaxGraphBytes = std::size_t{16U} * 1024U * 1024U;
constexpr std::uintmax_t kMaxSchemaBytes = std::size_t{4U} * 1024U * 1024U;

enum class Command : std::uint8_t {
    kNone = 0,
    kValidate,
    kRun,
    kReport,
};

struct CliOptions {
    Command command = Command::kNone;
    std::filesystem::path input_path;
    std::filesystem::path snapshot_path;
    std::filesystem::path html_path;
    std::filesystem::path cache_root;
    std::string run_id;
    std::string workflow_name;
    std::vector<std::filesystem::path> payload_schema_paths;
    bool enable_example_executors = false;
    bool help = false;
};

struct ParseResult {
    bool ok = false;
    bool show_help = false;
    std::string message;
    CliOptions options;
};

struct LoadedGraph {
    blueprint::Graph graph;
    compiler::CompileOptions compile_options;
};

std::ostream& out_stream(const CliStreams& streams) {
    return streams.out == nullptr ? std::cout : *streams.out;
}

std::ostream& err_stream(const CliStreams& streams) {
    return streams.err == nullptr ? std::cerr : *streams.err;
}

bool starts_with_dash(std::string_view text) {
    return text.size() >= 2 && text[0] == '-' && text[1] == '-';
}

std::string usage() {
    return "Usage:\n"
           "  openocean_cli validate <graph.json> [--payload-schema <schema.json>] "
           "[--enable-example-executors]\n"
           "  openocean_cli run <graph.json> --snapshot <snapshot.json> "
           "[--cache-root <dir>] [--run-id <id>] [--workflow-name <name>] "
           "[--payload-schema <schema.json>] [--enable-example-executors]\n"
           "  openocean_cli report <snapshot.json> --html <report.html>\n";
}

std::optional<Command> parse_command(std::string_view text) {
    if (text == "validate") return Command::kValidate;
    if (text == "run") return Command::kRun;
    if (text == "report") return Command::kReport;
    return std::nullopt;
}

bool takes_value(std::string_view option) {
    return option == "--snapshot" || option == "--html" || option == "--cache-root" ||
           option == "--run-id" || option == "--workflow-name" || option == "--payload-schema";
}

ParseResult parse_args(int argc, const char* const* argv) {
    ParseResult parsed;
    if (argc <= 1 || argv == nullptr) {
        parsed.message = "missing command";
        return parsed;
    }

    const std::string_view command_text = argv[1] == nullptr ? "" : argv[1];
    if (command_text == "--help" || command_text == "-h") {
        parsed.ok = true;
        parsed.show_help = true;
        parsed.options.help = true;
        return parsed;
    }

    auto command = parse_command(command_text);
    if (!command.has_value()) {
        parsed.message = "unknown command: " + std::string(command_text);
        return parsed;
    }
    parsed.options.command = *command;

    for (int i = 2; i < argc; ++i) {
        const std::string arg = argv[i] == nullptr ? "" : argv[i];
        if (arg == "--help" || arg == "-h") {
            parsed.ok = true;
            parsed.show_help = true;
            parsed.options.help = true;
            return parsed;
        }

        auto require_value = [&](std::string_view option) -> std::optional<std::string> {
            if (i + 1 >= argc || argv[i + 1] == nullptr || starts_with_dash(argv[i + 1])) {
                parsed.message = "option requires a value: " + std::string(option);
                return std::nullopt;
            }
            ++i;
            return std::string(argv[i]);
        };

        if (takes_value(arg)) {
            auto value = require_value(arg);
            if (!value.has_value()) return parsed;
            if (arg == "--snapshot") {
                if (parsed.options.command != Command::kRun) {
                    parsed.message = "--snapshot is only valid for run";
                    return parsed;
                }
                parsed.options.snapshot_path = *value;
            } else if (arg == "--html") {
                if (parsed.options.command != Command::kReport) {
                    parsed.message = "--html is only valid for report";
                    return parsed;
                }
                parsed.options.html_path = *value;
            } else if (arg == "--cache-root") {
                if (parsed.options.command != Command::kRun) {
                    parsed.message = "--cache-root is only valid for run";
                    return parsed;
                }
                parsed.options.cache_root = *value;
            } else if (arg == "--run-id") {
                if (parsed.options.command != Command::kRun) {
                    parsed.message = "--run-id is only valid for run";
                    return parsed;
                }
                parsed.options.run_id = *value;
            } else if (arg == "--workflow-name") {
                if (parsed.options.command != Command::kRun) {
                    parsed.message = "--workflow-name is only valid for run";
                    return parsed;
                }
                parsed.options.workflow_name = *value;
            } else if (arg == "--payload-schema") {
                if (parsed.options.command == Command::kReport) {
                    parsed.message = "--payload-schema is not valid for report";
                    return parsed;
                }
                parsed.options.payload_schema_paths.emplace_back(*value);
            }
            continue;
        }

        if (arg == "--enable-example-executors") {
            if (parsed.options.command == Command::kReport) {
                parsed.message = "--enable-example-executors is not valid for report";
                return parsed;
            }
            parsed.options.enable_example_executors = true;
            continue;
        }

        if (starts_with_dash(arg)) {
            parsed.message = "unknown option: " + arg;
            return parsed;
        }

        if (!parsed.options.input_path.empty()) {
            parsed.message = "unexpected positional argument: " + arg;
            return parsed;
        }
        parsed.options.input_path = arg;
    }

    if (parsed.options.input_path.empty()) {
        parsed.message = "missing input path";
        return parsed;
    }
    if (parsed.options.command == Command::kRun && parsed.options.snapshot_path.empty()) {
        parsed.message = "run requires --snapshot";
        return parsed;
    }
    if (parsed.options.command == Command::kReport && parsed.options.html_path.empty()) {
        parsed.message = "report requires --html";
        return parsed;
    }

    parsed.ok = true;
    return parsed;
}

Result<std::string> read_text_file(const std::filesystem::path& path,
                                   std::uintmax_t max_bytes) noexcept {
    if (path.empty()) {
        return Result<std::string>::Error(ErrorCode::kInvalidArgument,
                                          "input path must not be empty");
    }

    std::error_code ec;
    if (!std::filesystem::exists(path, ec) || ec) {
        return Result<std::string>::Error(ErrorCode::kFileNotFound,
                                          "input file does not exist: " + path.string());
    }
    if (!std::filesystem::is_regular_file(path, ec) || ec) {
        return Result<std::string>::Error(ErrorCode::kInvalidArgument,
                                          "input path is not a regular file: " + path.string());
    }
    const auto size = std::filesystem::file_size(path, ec);
    if (ec) {
        return Result<std::string>::Error(ErrorCode::kIoError,
                                          "unable to inspect input file: " + path.string());
    }
    if (size > max_bytes) {
        return Result<std::string>::Error(ErrorCode::kResourceExhausted,
                                          "input file exceeds safety limit: " + path.string());
    }

    std::ifstream file(path, std::ios::binary);
    if (!file.is_open()) {
        return Result<std::string>::Error(ErrorCode::kIoError,
                                          "unable to open input file: " + path.string());
    }
    std::ostringstream buffer;
    buffer << file.rdbuf();
    if (!file.good() && !file.eof()) {
        return Result<std::string>::Error(ErrorCode::kIoError,
                                          "failed to read input file: " + path.string());
    }
    return Result<std::string>::Ok(buffer.str());
}

Status validate_output_path(const std::filesystem::path& path) noexcept {
    if (path.empty()) {
        return Status::Error(ErrorCode::kInvalidArgument, "output path must not be empty");
    }
    if (!path.has_filename()) {
        return Status::Error(ErrorCode::kInvalidArgument,
                             "output path must include a file name: " + path.string());
    }
    const auto parent = path.parent_path();
    if (!parent.empty()) {
        std::error_code ec;
        if (!std::filesystem::exists(parent, ec) || ec) {
            return Status::Error(ErrorCode::kFileNotFound,
                                 "output parent directory does not exist: " + parent.string());
        }
        if (!std::filesystem::is_directory(parent, ec) || ec) {
            return Status::Error(ErrorCode::kInvalidArgument,
                                 "output parent path is not a directory: " + parent.string());
        }
    }
    return Status::Ok();
}

Status write_text_file_atomic(const std::filesystem::path& path, std::string_view text) noexcept {
    auto validation = validate_output_path(path);
    if (!validation.ok()) return validation;

    resource::AtomicFileWriter writer(path.string());
    auto open_status = writer.open();
    if (!open_status.ok()) return open_status;
    auto write_status = writer.write(text.data(), text.size());
    if (!write_status.ok()) {
        writer.rollback();
        return write_status;
    }
    return writer.commit();
}

contracts::FieldSchema payload_field(std::string id, contracts::PayloadValueType type,
                                     bool required = true) {
    contracts::FieldSchema field;
    field.id = std::move(id);
    field.type = type;
    field.required = required;
    return field;
}

contracts::PayloadSchema payload_schema(std::string schema_id,
                                        std::vector<contracts::FieldSchema> fields) {
    contracts::PayloadSchema schema;
    schema.schema_id = std::move(schema_id);
    schema.schema_version = "1.0.0";
    schema.fields = std::move(fields);
    return schema;
}

std::vector<contracts::PayloadSchema> example_payload_schemas() {
    return {
        payload_schema("example.arithmetic.sum_request.v1",
                       {
                           payload_field("lhs", contracts::PayloadValueType::kInt64),
                           payload_field("rhs", contracts::PayloadValueType::kInt64),
                       }),
        payload_schema("example.arithmetic.sum_result.v1",
                       {
                           payload_field("sum", contracts::PayloadValueType::kInt64),
                       }),
        payload_schema("vendor.source.v1",
                       {
                           payload_field("input", contracts::PayloadValueType::kJson),
                       }),
        payload_schema(
            "vendor.consumer.v1",
            {
                payload_field("selected_channel", contracts::PayloadValueType::kFloat64),
                payload_field("fallback_threshold", contracts::PayloadValueType::kFloat64),
                payload_field("fixed_label", contracts::PayloadValueType::kString),
            }),
    };
}

void append_unique_schema(std::vector<contracts::PayloadSchema>& schemas,
                          contracts::PayloadSchema schema) {
    const auto exists = std::any_of(schemas.begin(), schemas.end(), [&](const auto& candidate) {
        return candidate.schema_id == schema.schema_id;
    });
    if (!exists) schemas.push_back(std::move(schema));
}

Result<std::vector<contracts::PayloadSchema>> load_payload_schemas(
    const CliOptions& options) noexcept {
    std::vector<contracts::PayloadSchema> schemas;
    for (const auto& path : options.payload_schema_paths) {
        auto text = read_text_file(path, kMaxSchemaBytes);
        if (text.is_error())
            return Result<std::vector<contracts::PayloadSchema>>::Error(text.status());

        auto parsed = contracts::PayloadSchema::from_json(text.value());
        if (parsed.is_error())
            return Result<std::vector<contracts::PayloadSchema>>::Error(parsed.status());
        schemas.push_back(std::move(parsed).value());
    }

    if (options.enable_example_executors) {
        for (auto schema : example_payload_schemas())
            append_unique_schema(schemas, std::move(schema));
    }
    return Result<std::vector<contracts::PayloadSchema>>::Ok(std::move(schemas));
}

runtime::RunContext::DataPayload json_payload(const nlohmann::json& json) {
    const auto text = json.dump();
    return runtime::RunContext::DataPayload(text.begin(), text.end());
}

std::string payload_text(const runtime::RunContext::DataPayload& payload) {
    return std::string(payload.begin(), payload.end());
}

runtime::NodeExecutorRegistry example_executor_registry() {
    runtime::NodeExecutorRegistry registry;
    if (!registry.register_executor("ExampleLiteralPair", [](const compiler::PlanNode& node,
                                                             runtime::RunContext& ctx) {
            ctx.put_data(node.node_id, "out", "example.arithmetic.sum_request.v1",
                         "example.arithmetic.SumRequest", json_payload({{"lhs", 1}, {"rhs", 1}}));
        })) {
        throw std::runtime_error("failed to register ExampleLiteralPair executor");
    }
    if (!registry.register_executor(
            "ExampleAdder", [](const compiler::PlanNode& node, runtime::RunContext& ctx) {
                const auto payload =
                    ctx.get_data(node.node_id, "in", "example.arithmetic.sum_request.v1",
                                 "example.arithmetic.SumRequest");
                const auto request = io::parse_json_or_throw(payload_text(payload));
                const auto sum =
                    request.at("lhs").get<std::int64_t>() + request.at("rhs").get<std::int64_t>();
                ctx.put_data(node.node_id, "out", "example.arithmetic.sum_result.v1",
                             "example.arithmetic.SumResult", json_payload({{"sum", sum}}));
            })) {
        throw std::runtime_error("failed to register ExampleAdder executor");
    }
    if (!registry.register_executor(
            "PayloadProducer", [](const compiler::PlanNode& node, runtime::RunContext& ctx) {
                ctx.put_data(
                    node.node_id, "out", "vendor.source.v1", "m13.source",
                    json_payload({{"input", {{"channels", nlohmann::json::array({10.0, 20.0})}}}}));
            })) {
        throw std::runtime_error("failed to register PayloadProducer executor");
    }
    if (!registry.register_executor(
            "PayloadConsumer", [](const compiler::PlanNode& node, runtime::RunContext& ctx) {
                const auto payload =
                    ctx.get_data(node.node_id, "in", "vendor.consumer.v1", "m13.consumer");
                const auto input = io::parse_json_or_throw(payload_text(payload));
                if (input.at("selected_channel").get<double>() != 41.0 ||
                    input.at("fallback_threshold").get<double>() != 12.5 ||
                    input.at("fixed_label").get<std::string>() != "static") {
                    throw std::runtime_error("unexpected mapped payload");
                }
            })) {
        throw std::runtime_error("failed to register PayloadConsumer executor");
    }
    return registry;
}

compiler::CompileOptions compile_options_from_schemas(
    std::vector<contracts::PayloadSchema> schemas) {
    compiler::CompileOptions options;
    options.require_registered_pin_types = false;
    options.require_external_input_adapters = false;
    options.enforce_streaming_contracts = false;
    options.enforce_payload_contracts = !schemas.empty();
    options.payload_schemas = std::move(schemas);
    return options;
}

Result<LoadedGraph> load_graph_for_cli(const CliOptions& options) noexcept try {
    auto graph_text = read_text_file(options.input_path, kMaxGraphBytes);
    if (graph_text.is_error()) return Result<LoadedGraph>::Error(graph_text.status());

    auto parsed_json = io::parse_json(graph_text.value());
    if (!parsed_json.ok() || !parsed_json.value().is_object()) {
        return Result<LoadedGraph>::Error(
            ErrorCode::kJsonSyntax,
            "graph file is not a valid JSON object: " + options.input_path.string());
    }

    auto schemas = load_payload_schemas(options);
    if (schemas.is_error()) return Result<LoadedGraph>::Error(schemas.status());

    LoadedGraph loaded;
    auto graph = blueprint::Graph::from_json_value(parsed_json.value());
    if (!graph.ok()) return Result<LoadedGraph>::Error(graph.status());
    loaded.graph = std::move(graph).value();
    loaded.compile_options = compile_options_from_schemas(std::move(schemas).value());
    return Result<LoadedGraph>::Ok(std::move(loaded));
} catch (const std::exception& error) {
    return Result<LoadedGraph>::Error(ErrorCode::kParseError, error.what());
} catch (...) {
    return Result<LoadedGraph>::Error(ErrorCode::kParseError, "invalid graph input");
}

nlohmann::json diagnostic_to_json(const diagnostics::Diagnostic& diagnostic) {
    return {
        {"severity", std::string(diagnostics::to_string(diagnostic.severity))},
        {"code", diagnostic.code},
        {"message", diagnostic.message},
        {"run_id", diagnostic.run_id},
        {"node_id", diagnostic.node_id},
        {"pin_id", diagnostic.pin_id},
        {"field_path", diagnostic.field_path},
        {"suggestion", diagnostic.suggestion},
        {"asset_id", diagnostic.asset_id},
        {"call_site_path", diagnostic.call_site_path},
    };
}

nlohmann::json status_to_json(const Status& status) {
    return {
        {"ok", status.ok()},
        {"code", std::string(to_string(status.code()))},
        {"message", status.message()},
        {"location", status.location()},
        {"node_id", status.node_id()},
        {"pin_id", status.pin_id()},
        {"field_path", status.field_path()},
        {"suggestion", status.suggestion()},
    };
}

nlohmann::json result_to_json(std::string_view command, const api::RunnerResult& result) {
    nlohmann::json diagnostics = nlohmann::json::array();
    for (const auto& diagnostic : result.diagnostics) {
        diagnostics.push_back(diagnostic_to_json(diagnostic));
    }

    nlohmann::json json{
        {"command", std::string(command)},
        {"ok", result.ok()},
        {"stage", std::string(api::to_string(result.stage))},
        {"status", std::string(api::to_string(result.status))},
        {"snapshot_path", result.snapshot_path.string()},
        {"diagnostics", std::move(diagnostics)},
        {"snapshot_status", status_to_json(result.snapshot_status)},
    };
    if (result.plan.has_value()) {
        json["plan"] = {
            {"id", result.plan->id},
            {"graph_id", result.plan->graph_id},
            {"node_count", result.plan->nodes.size()},
            {"edge_count", result.plan->edges.size()},
        };
    }
    json["execution"] = {
        {"total_tasks", result.execution.total_tasks},
        {"succeeded", result.execution.succeeded},
        {"failed", result.execution.failed},
        {"cancelled", result.execution.cancelled},
        {"paused", result.execution.paused},
        {"skipped_by_cache", result.execution.skipped_by_cache},
        {"skipped_by_resume", result.execution.skipped_by_resume},
        {"skipped_by_control", result.execution.skipped_by_control},
        {"handled_failures", result.execution.handled_failures},
        {"completed_with_recovery", result.execution.completed_with_recovery},
        {"all_succeeded", result.execution.all_succeeded},
    };
    return json;
}

void emit_json(std::ostream& out, const nlohmann::json& json) { out << json.dump(2) << '\n'; }

int emit_status_error(const CliStreams& streams, std::string_view command, const Status& status) {
    err_stream(streams) << status.message() << '\n';
    emit_json(out_stream(streams), {
                                       {"command", std::string(command)},
                                       {"ok", false},
                                       {"status", status_to_json(status)},
                                   });
    return kExitFailure;
}

std::string workflow_name_for(const CliOptions& options, const blueprint::Graph& graph) {
    if (!options.workflow_name.empty()) return options.workflow_name;
    if (!graph.metadata.name.empty()) return graph.metadata.name;
    if (!graph.id.empty()) return graph.id;
    return "openocean-workflow";
}

int run_validate(const CliOptions& options, const CliStreams& streams) {
    auto loaded = load_graph_for_cli(options);
    if (loaded.is_error()) return emit_status_error(streams, "validate", loaded.status());
    auto loaded_value = std::move(loaded).value();

    api::RunnerRequest request;
    request.graph = std::move(loaded_value.graph);
    request.compile_options = std::move(loaded_value.compile_options);
    request.run_id = "validate";
    request.workflow_name = workflow_name_for(options, request.graph);

    api::Runner runner;
    auto result = runner.compile(request);
    emit_json(out_stream(streams), result_to_json("validate", result));
    return result.ok() ? kExitOk : kExitFailure;
}

int run_execute(const CliOptions& options, const CliStreams& streams) {
    auto loaded = load_graph_for_cli(options);
    if (loaded.is_error()) return emit_status_error(streams, "run", loaded.status());
    auto loaded_value = std::move(loaded).value();

    auto registry = options.enable_example_executors ? example_executor_registry()
                                                     : runtime::NodeExecutorRegistry{};

    api::RunnerRequest request;
    request.graph = std::move(loaded_value.graph);
    request.compile_options = std::move(loaded_value.compile_options);
    request.run_id = options.run_id.empty() ? "openocean-cli-run" : options.run_id;
    request.workflow_name = workflow_name_for(options, request.graph);
    request.cache_root = options.cache_root;
    request.snapshot_path = options.snapshot_path;
    request.node_executors = &registry;

    api::Runner runner;
    auto result = runner.run(request);
    emit_json(out_stream(streams), result_to_json("run", result));
    return result.ok() ? kExitOk : kExitFailure;
}

int run_report(const CliOptions& options, const CliStreams& streams) {
    provenance::ProvenanceWriter writer;
    auto snapshot = writer.read_json(options.input_path);
    if (snapshot.is_error()) return emit_status_error(streams, "report", snapshot.status());

    report::HtmlReportBuilder builder;
    const auto html = builder.render(snapshot.value());
    const auto status = write_text_file_atomic(options.html_path, html);
    if (!status.ok()) return emit_status_error(streams, "report", status);

    emit_json(out_stream(streams), {
                                       {"command", "report"},
                                       {"ok", true},
                                       {"snapshot_path", options.input_path.string()},
                                       {"html_path", options.html_path.string()},
                                   });
    return kExitOk;
}

}  // namespace

int run(int argc, const char* const* argv, CliStreams streams) {
    if (argc == 2 && argv != nullptr && argv[1] != nullptr &&
        std::string_view(argv[1]) == "--version") {
        out_stream(streams) << product_version_banner("openocean_cli") << '\n';
        return kExitOk;
    }
    const auto parsed = parse_args(argc, argv);
    if (parsed.show_help) {
        out_stream(streams) << usage();
        return kExitOk;
    }
    if (!parsed.ok) {
        err_stream(streams) << parsed.message << "\n\n" << usage();
        return kExitUsage;
    }

    switch (parsed.options.command) {
        case Command::kValidate:
            return run_validate(parsed.options, streams);
        case Command::kRun:
            return run_execute(parsed.options, streams);
        case Command::kReport:
            return run_report(parsed.options, streams);
        case Command::kNone:
            break;
    }

    err_stream(streams) << "missing command\n\n" << usage();
    return kExitUsage;
}

}  // namespace cli
}  // namespace openocean
