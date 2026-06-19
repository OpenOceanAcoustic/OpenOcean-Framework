#include "openocean/compiler/graph_compiler.hpp"
#include "openocean/nodes/builtin_nodes.hpp"
#include "openocean/plugin/manifest.hpp"
#include "openocean/runtime/dag_executor.hpp"
#include "openocean/runtime/run_context.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using namespace openocean;

namespace {

nodes::DataPayload bytes(std::string_view text) {
    return nodes::DataPayload(text.begin(), text.end());
}

std::string text(const nodes::DataPayload& payload) {
    return std::string(payload.begin(), payload.end());
}

std::string file_text(const std::filesystem::path& path) {
    std::ifstream input(path, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
}

std::string diagnostics_text(const std::vector<diagnostics::Diagnostic>& diagnostics) {
    std::ostringstream out;
    for (const auto& diagnostic : diagnostics) {
        out << diagnostic.code << ':' << diagnostic.message << ';';
    }
    return out.str();
}

bool has_code(const std::vector<diagnostics::Diagnostic>& diagnostics, std::string_view code) {
    return std::any_of(diagnostics.begin(), diagnostics.end(), [&](const diagnostics::Diagnostic& diagnostic) {
        return diagnostic.code == code;
    });
}

struct TempDir {
    TempDir() {
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        root = std::filesystem::temp_directory_path() /
               ("openocean_builtin_nodes_" + std::to_string(stamp));
        std::filesystem::create_directories(root);
    }

    ~TempDir() {
        std::error_code ec;
        std::filesystem::remove_all(root, ec);
    }

    std::filesystem::path root;
};

blueprint::Pin input_pin(std::string id, std::string schema_id, std::string type_id) {
    blueprint::Pin pin;
    pin.id = std::move(id);
    pin.display_name = pin.id;
    pin.direction = blueprint::PinDirection::kInput;
    pin.kind = blueprint::PinKind::kData;
    pin.schema_id = std::move(schema_id);
    pin.type_id = std::move(type_id);
    return pin;
}

blueprint::Pin output_pin(std::string id, std::string schema_id, std::string type_id) {
    blueprint::Pin pin;
    pin.id = std::move(id);
    pin.display_name = pin.id;
    pin.direction = blueprint::PinDirection::kOutput;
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
    node.plugin_id = "openocean.builtin";
    node.contract_version = 1;
    return node;
}

blueprint::Edge edge(std::string id,
                     std::string from_node_id,
                     std::string from_pin_id,
                     std::string to_node_id,
                     std::string to_pin_id) {
    blueprint::Edge result;
    result.id = std::move(id);
    result.from_node_id = std::move(from_node_id);
    result.from_pin_id = std::move(from_pin_id);
    result.to_node_id = std::move(to_node_id);
    result.to_pin_id = std::move(to_pin_id);
    return result;
}

compiler::ExecutionPlan compile_or_fail(const blueprint::Graph& graph) {
    compiler::GraphCompiler compiler(nodes::builtin_type_registry());
    auto result = compiler.compile(graph);
    INFO(diagnostics_text(result.diagnostics));
    REQUIRE(result.ok());
    REQUIRE(result.plan.has_value());
    return *result.plan;
}

runtime::ExecutionResult execute_or_collect(const compiler::ExecutionPlan& plan,
                                            const nodes::BuiltinRuntimeOptions& options,
                                            runtime::RunContext& context) {
    runtime::NodeExecutorRegistry registry;
    auto installed = nodes::install_builtin_node_executors(registry, options);
    REQUIRE(installed.ok());

    runtime::DAGExecutor executor;
    executor.set_node_executor_registry(&registry);
    return executor.execute(plan, context);
}

blueprint::Graph unit_convert_save_graph() {
    blueprint::Graph graph;
    graph.id = "builtin_unit_convert_save";

    auto constant = graph_node("constant_m", "Builtin.Constant");
    constant.outputs.push_back(output_pin("value", "BuiltinUnitValue", "builtin.unit_value.m"));

    auto convert = graph_node("meters_to_km", "Builtin.UnitConvert");
    convert.inputs.push_back(input_pin("input", "BuiltinUnitValue", "builtin.unit_value.m"));
    convert.outputs.push_back(output_pin("output", "BuiltinUnitValue", "builtin.unit_value.km"));

    auto save = graph_node("save", "Builtin.DataSave");
    save.inputs.push_back(input_pin("data", "BuiltinUnitValue", "builtin.unit_value.km"));

    graph.nodes = {constant, convert, save};
    graph.edges = {
        edge("e_constant_convert", "constant_m", "value", "meters_to_km", "input"),
        edge("e_convert_save", "meters_to_km", "output", "save", "data"),
    };
    return graph;
}

blueprint::Graph parameter_merge_graph() {
    blueprint::Graph graph;
    graph.id = "builtin_parameter_merge";

    auto left = graph_node("left", "Builtin.Constant");
    left.outputs.push_back(output_pin("value", "BuiltinParameters", "builtin.parameters"));

    auto right = graph_node("right", "Builtin.Constant");
    right.outputs.push_back(output_pin("value", "BuiltinParameters", "builtin.parameters"));

    auto merge = graph_node("merge", "Builtin.ParameterMerge");
    merge.inputs.push_back(input_pin("left", "BuiltinParameters", "builtin.parameters"));
    merge.inputs.push_back(input_pin("right", "BuiltinParameters", "builtin.parameters"));
    merge.outputs.push_back(output_pin("parameters", "BuiltinParameters", "builtin.parameters"));

    graph.nodes = {left, right, merge};
    graph.edges = {
        edge("e_left_merge", "left", "value", "merge", "left"),
        edge("e_right_merge", "right", "value", "merge", "right"),
    };
    return graph;
}

blueprint::Graph parameter_map_graph() {
    blueprint::Graph graph;
    graph.id = "builtin_parameter_map";

    auto source = graph_node("source", "Builtin.Constant");
    source.outputs.push_back(output_pin("value", "BuiltinParameters", "builtin.parameters"));

    auto map = graph_node("map", "Builtin.ParameterMap");
    map.inputs.push_back(input_pin("input", "BuiltinParameters", "builtin.parameters"));
    map.outputs.push_back(output_pin("output", "BuiltinParameters", "builtin.parameters"));

    graph.nodes = {source, map};
    graph.edges = {edge("e_source_map", "source", "value", "map", "input")};
    return graph;
}

blueprint::Graph data_load_graph() {
    blueprint::Graph graph;
    graph.id = "builtin_data_load";
    auto load = graph_node("load", "Builtin.DataLoad");
    load.outputs.push_back(output_pin("data", "BuiltinData", "builtin.data"));
    graph.nodes = {load};
    return graph;
}

class StaticNode final : public nodes::BuiltinNode {
public:
    explicit StaticNode(std::string manifest_id)
        : descriptor_{std::move(manifest_id), "Static", {}, {}} {}

    [[nodiscard]] const nodes::BuiltinNodeDescriptor& descriptor() const noexcept override {
        return descriptor_;
    }

    [[nodiscard]] nodes::BuiltinNodeResult execute(const compiler::PlanNode&,
                                                   runtime::RunContext&,
                                                   const nodes::BuiltinRuntimeOptions&) const override {
        return nodes::BuiltinNodeResult::success();
    }

private:
    nodes::BuiltinNodeDescriptor descriptor_;
};

}  // namespace

TEST_CASE("BuiltinNodeRegistry exposes validated builtin contracts", "[unit][nodes]") {
    auto registry = nodes::make_default_builtin_node_registry();
    const auto descriptors = registry.descriptors();
    REQUIRE(descriptors.size() == 6);
    REQUIRE(registry.find_node("Builtin.Constant") != nullptr);
    REQUIRE(registry.find_node("Builtin.ParameterMerge") != nullptr);
    REQUIRE(registry.find_node("Builtin.ParameterMap") != nullptr);
    REQUIRE(registry.find_node("Builtin.UnitConvert") != nullptr);
    REQUIRE(registry.find_node("Builtin.DataLoad") != nullptr);
    REQUIRE(registry.find_node("Builtin.DataSave") != nullptr);
    REQUIRE(registry.find_node("Builtin.Unknown") == nullptr);

    plugin::PluginManifestValidator validator;
    auto validation = validator.validate(nodes::builtin_plugin_manifest());
    INFO(diagnostics_text(validation.diagnostics));
    REQUIRE(validation.ok());

    auto type_registry = nodes::builtin_type_registry();
    REQUIRE(type_registry.find_type("builtin.parameters") != nullptr);
    REQUIRE(type_registry.find_type("builtin.unit_value.m") != nullptr);
    REQUIRE(type_registry.find_type("builtin.unit_value.km") != nullptr);

    auto direct_unit_connection = type_registry.check_connection("builtin.unit_value.m",
                                                                 "builtin.unit_value.km");
    REQUIRE_FALSE(direct_unit_connection.ok());
}

TEST_CASE("BuiltinNodeRegistry rejects empty and duplicate node ids", "[unit][nodes]") {
    nodes::BuiltinNodeRegistry registry;
    REQUIRE(registry.register_node(std::make_shared<StaticNode>("")).is_error());
    REQUIRE(registry.register_node(std::make_shared<StaticNode>("Builtin.Test")).ok());
    REQUIRE(registry.register_node(std::make_shared<StaticNode>("Builtin.Test")).is_error());
}

TEST_CASE("Builtin nodes run a compiled Constant -> UnitConvert -> DataSave workflow", "[unit][nodes]") {
    TempDir temp;
    const auto output_path = temp.root / "converted.json";
    auto plan = compile_or_fail(unit_convert_save_graph());

    nodes::BuiltinRuntimeOptions options;
    options.constant_payloads["constant_m"] = bytes(R"({"value":1500.0,"unit":"m"})");
    options.unit_targets["meters_to_km"] = "km";
    options.save_paths["save"] = output_path;

    runtime::RunContext context("run_builtin_e2e", "builtin e2e");
    const auto result = execute_or_collect(plan, options, context);
    INFO(diagnostics_text(context.diagnostic_sink().collect_all()));
    REQUIRE(result.all_succeeded);

    const auto saved = nlohmann::json::parse(file_text(output_path));
    REQUIRE(saved["value"].get<double>() == Catch::Approx(1.5));
    REQUIRE(saved["unit"].get<std::string>() == "km");
}

TEST_CASE("Constant fails with a diagnostic when payload is not configured", "[unit][nodes]") {
    blueprint::Graph graph;
    graph.id = "builtin_constant_missing_payload";
    auto constant = graph_node("constant", "Builtin.Constant");
    constant.outputs.push_back(output_pin("value", "BuiltinData", "builtin.data"));
    graph.nodes = {constant};

    auto plan = compile_or_fail(graph);
    runtime::RunContext context("run_missing_constant", "missing constant");
    const auto result = execute_or_collect(plan, {}, context);

    const auto diagnostics = context.diagnostic_sink().collect_all();
    REQUIRE(result.failed == 1);
    REQUIRE(has_code(diagnostics, "OO-NODES-CONSTANT-001"));
}

TEST_CASE("ParameterMerge merges objects and rejects duplicate keys by default", "[unit][nodes]") {
    auto plan = compile_or_fail(parameter_merge_graph());

    nodes::BuiltinRuntimeOptions options;
    options.constant_payloads["left"] = bytes(R"({"source_depth_m":120.0})");
    options.constant_payloads["right"] = bytes(R"({"receiver_depth_m":80.0})");

    runtime::RunContext success_context("run_parameter_merge", "parameter merge");
    auto result = execute_or_collect(plan, options, success_context);
    INFO(diagnostics_text(success_context.diagnostic_sink().collect_all()));
    REQUIRE(result.all_succeeded);

    const auto payload = success_context.get_data("merge",
                                                  "parameters",
                                                  "BuiltinParameters",
                                                  "builtin.parameters");
    const auto merged = nlohmann::json::parse(text(payload));
    REQUIRE(merged["source_depth_m"].get<double>() == Catch::Approx(120.0));
    REQUIRE(merged["receiver_depth_m"].get<double>() == Catch::Approx(80.0));

    options.constant_payloads["right"] = bytes(R"({"source_depth_m":140.0})");
    runtime::RunContext failure_context("run_parameter_merge_duplicate", "parameter merge duplicate");
    result = execute_or_collect(plan, options, failure_context);
    const auto diagnostics = failure_context.diagnostic_sink().collect_all();
    REQUIRE(result.failed == 1);
    REQUIRE(has_code(diagnostics, "OO-NODES-PARAM-003"));
}

TEST_CASE("ParameterMap remaps object keys and rejects duplicate targets", "[unit][nodes]") {
    auto plan = compile_or_fail(parameter_map_graph());

    nodes::BuiltinRuntimeOptions options;
    options.constant_payloads["source"] = bytes(R"({"range_m":2500.0,"name":"trial"})");
    options.parameter_maps["map"] = {{"range_m", "range"}, {"name", "label"}};

    runtime::RunContext success_context("run_parameter_map", "parameter map");
    auto result = execute_or_collect(plan, options, success_context);
    INFO(diagnostics_text(success_context.diagnostic_sink().collect_all()));
    REQUIRE(result.all_succeeded);

    auto payload = success_context.get_data("map",
                                            "output",
                                            "BuiltinParameters",
                                            "builtin.parameters");
    auto mapped = nlohmann::json::parse(text(payload));
    REQUIRE(mapped["range"].get<double>() == Catch::Approx(2500.0));
    REQUIRE(mapped["label"].get<std::string>() == "trial");

    options.parameter_maps["map"] = {{"range_m", "same"}, {"name", "same"}};
    runtime::RunContext failure_context("run_parameter_map_duplicate", "parameter map duplicate");
    result = execute_or_collect(plan, options, failure_context);
    const auto diagnostics = failure_context.diagnostic_sink().collect_all();
    REQUIRE(result.failed == 1);
    REQUIRE(has_code(diagnostics, "OO-NODES-MAP-004"));
}

TEST_CASE("Builtin input binding diagnostics reject missing inputs", "[unit][nodes]") {
    blueprint::Graph graph;
    graph.id = "builtin_missing_input";
    auto map = graph_node("map", "Builtin.ParameterMap");
    map.inputs.push_back(input_pin("input", "BuiltinParameters", "builtin.parameters"));
    map.outputs.push_back(output_pin("output", "BuiltinParameters", "builtin.parameters"));
    graph.nodes = {map};

    auto plan = compile_or_fail(graph);
    runtime::RunContext context("run_missing_input", "missing input");
    const auto result = execute_or_collect(plan, {}, context);

    const auto diagnostics = context.diagnostic_sink().collect_all();
    REQUIRE(result.failed == 1);
    REQUIRE(has_code(diagnostics, "OO-NODES-INPUT-001"));
}

TEST_CASE("UnitConvert rejects incompatible unit dimensions", "[unit][nodes]") {
    blueprint::Graph graph;
    graph.id = "builtin_bad_unit_dimension";

    auto constant = graph_node("constant_m", "Builtin.Constant");
    constant.outputs.push_back(output_pin("value", "BuiltinUnitValue", "builtin.unit_value.m"));

    auto convert = graph_node("meters_to_seconds", "Builtin.UnitConvert");
    convert.inputs.push_back(input_pin("input", "BuiltinUnitValue", "builtin.unit_value.m"));
    convert.outputs.push_back(output_pin("output", "BuiltinUnitValue", "builtin.unit_value.s"));

    graph.nodes = {constant, convert};
    graph.edges = {edge("e_constant_convert", "constant_m", "value", "meters_to_seconds", "input")};

    auto plan = compile_or_fail(graph);
    nodes::BuiltinRuntimeOptions options;
    options.constant_payloads["constant_m"] = bytes(R"({"value":1500.0,"unit":"m"})");
    options.unit_targets["meters_to_seconds"] = "s";

    runtime::RunContext context("run_bad_unit_dimension", "bad unit dimension");
    const auto result = execute_or_collect(plan, options, context);
    const auto diagnostics = context.diagnostic_sink().collect_all();
    REQUIRE(result.failed == 1);
    REQUIRE(has_code(diagnostics, "OO-NODES-UNIT-008"));
}

TEST_CASE("DataLoad loads object payloads and rejects malformed or unsafe paths", "[unit][nodes]") {
    TempDir temp;
    const auto good_path = temp.root / "payload.json";
    {
        std::ofstream out(good_path, std::ios::binary);
        out << R"({"samples":[1,2,3]})";
    }

    auto plan = compile_or_fail(data_load_graph());
    nodes::BuiltinRuntimeOptions options;
    options.load_paths["load"] = good_path;

    runtime::RunContext success_context("run_data_load", "data load");
    auto result = execute_or_collect(plan, options, success_context);
    INFO(diagnostics_text(success_context.diagnostic_sink().collect_all()));
    REQUIRE(result.all_succeeded);
    auto payload = success_context.get_data("load", "data", "BuiltinData", "builtin.data");
    REQUIRE(nlohmann::json::parse(text(payload))["samples"].size() == 3);

    const auto bad_json_path = temp.root / "bad.json";
    {
        std::ofstream out(bad_json_path, std::ios::binary);
        out << "{";
    }
    options.load_paths["load"] = bad_json_path;
    runtime::RunContext bad_json_context("run_data_load_bad_json", "data load bad json");
    result = execute_or_collect(plan, options, bad_json_context);
    REQUIRE(result.failed == 1);
    REQUIRE(has_code(bad_json_context.diagnostic_sink().collect_all(), "OO-NODES-LOAD-008"));

    options.load_paths["load"] = temp.root / ".." / "unsafe.json";
    runtime::RunContext unsafe_context("run_data_load_unsafe", "data load unsafe");
    result = execute_or_collect(plan, options, unsafe_context);
    REQUIRE(result.failed == 1);
    REQUIRE(has_code(unsafe_context.diagnostic_sink().collect_all(), "OO-NODES-LOAD-002"));
}

TEST_CASE("DataSave rejects overwrite unless explicitly allowed", "[unit][nodes]") {
    TempDir temp;
    const auto output_path = temp.root / "existing.json";
    {
        std::ofstream out(output_path, std::ios::binary);
        out << R"({"old":true})";
    }

    blueprint::Graph graph;
    graph.id = "builtin_save_overwrite";
    auto constant = graph_node("constant", "Builtin.Constant");
    constant.outputs.push_back(output_pin("value", "BuiltinData", "builtin.data"));
    auto save = graph_node("save", "Builtin.DataSave");
    save.inputs.push_back(input_pin("data", "BuiltinData", "builtin.data"));
    graph.nodes = {constant, save};
    graph.edges = {edge("e_constant_save", "constant", "value", "save", "data")};

    auto plan = compile_or_fail(graph);
    nodes::BuiltinRuntimeOptions options;
    options.constant_payloads["constant"] = bytes(R"({"new":true})");
    options.save_paths["save"] = output_path;

    runtime::RunContext context("run_save_overwrite", "save overwrite");
    const auto result = execute_or_collect(plan, options, context);
    REQUIRE(result.failed == 1);
    REQUIRE(has_code(context.diagnostic_sink().collect_all(), "OO-NODES-SAVE-004"));
    REQUIRE(nlohmann::json::parse(file_text(output_path))["old"].get<bool>());
}
