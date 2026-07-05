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

template <typename Range>
bool contains_text(const Range& values, std::string_view expected) {
    return std::any_of(values.begin(), values.end(), [&](const auto& value) {
        return value == expected;
    });
}

const runtime::ExecutionEvent* find_event(const std::vector<runtime::ExecutionEvent>& events,
                                          runtime::ExecutionEvent::Type type,
                                          std::string_view node_id) {
    const auto it = std::find_if(events.begin(), events.end(), [&](const runtime::ExecutionEvent& event) {
        return event.type == type && event.node_id == node_id;
    });
    return it == events.end() ? nullptr : &(*it);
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

blueprint::Graph builtin_min_connectivity_graph() {
    blueprint::Graph graph;
    graph.id = "builtin_min_connectivity";

    auto constant = graph_node("raw_range", "Builtin.Constant");
    constant.outputs.push_back(output_pin("value", "BuiltinParameters", "builtin.parameters"));

    auto map = graph_node("map_to_unit_value", "Builtin.ParameterMap");
    map.inputs.push_back(input_pin("input", "BuiltinParameters", "builtin.parameters"));
    map.outputs.push_back(output_pin("output", "BuiltinUnitValue", "builtin.unit_value.m"));

    auto convert = graph_node("meters_to_km", "Builtin.UnitConvert");
    convert.inputs.push_back(input_pin("input", "BuiltinUnitValue", "builtin.unit_value.m"));
    convert.outputs.push_back(output_pin("output", "BuiltinUnitValue", "builtin.unit_value.km"));

    auto save = graph_node("save", "Builtin.DataSave");
    save.inputs.push_back(input_pin("data", "BuiltinUnitValue", "builtin.unit_value.km"));

    graph.nodes = {constant, map, convert, save};
    graph.edges = {
        edge("e_constant_map", "raw_range", "value", "map_to_unit_value", "input"),
        edge("e_map_convert", "map_to_unit_value", "output", "meters_to_km", "input"),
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

blueprint::Graph parameter_map_unsupported_output_schema_graph() {
    blueprint::Graph graph;
    graph.id = "builtin_parameter_map_bad_output_schema";

    auto source = graph_node("source", "Builtin.Constant");
    source.outputs.push_back(output_pin("value", "BuiltinParameters", "builtin.parameters"));

    auto map = graph_node("map", "Builtin.ParameterMap");
    map.inputs.push_back(input_pin("input", "BuiltinParameters", "builtin.parameters"));
    map.outputs.push_back(output_pin("output", "BuiltinData", "builtin.data"));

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
    REQUIRE(descriptors.size() == 16);
    REQUIRE(registry.find_node("Builtin.Constant") != nullptr);
    REQUIRE(registry.find_node("Builtin.Value.Number") != nullptr);
    REQUIRE(registry.find_node("Builtin.Value.Enum") != nullptr);
    REQUIRE(registry.find_node("Builtin.Value.Json") != nullptr);
    REQUIRE(registry.find_node("Builtin.Sink.SaveJson") != nullptr);
    REQUIRE(registry.find_node("Builtin.Sink.SaveArtifact") != nullptr);
    REQUIRE(registry.find_node("Builtin.Sink.PlotPreview") != nullptr);
    REQUIRE(registry.find_node("Builtin.ParameterMerge") != nullptr);
    REQUIRE(registry.find_node("Builtin.ParameterMap") != nullptr);
    REQUIRE(registry.find_node("Builtin.UnitConvert") != nullptr);
    REQUIRE(registry.find_node("Builtin.DataLoad") != nullptr);
    REQUIRE(registry.find_node("Builtin.DataSave") != nullptr);
    REQUIRE(registry.find_node("Builtin.Unknown") == nullptr);

    plugin::PluginManifestValidator validator;
    auto manifest = nodes::builtin_plugin_manifest();
    auto validation = validator.validate(manifest);
    INFO(diagnostics_text(validation.diagnostics));
    REQUIRE(validation.ok());
    const auto manifest_round_trip = plugin::PluginManifest::from_json(manifest.to_json());
    REQUIRE(manifest_round_trip == manifest);

    const auto* constant = manifest.find_node("Builtin.Constant");
    REQUIRE(constant != nullptr);
    REQUIRE(contains_text(constant->output_schemas, "BuiltinValue"));
    REQUIRE(contains_text(constant->output_schemas, "BuiltinParameters"));
    REQUIRE(contains_text(constant->output_schemas, "BuiltinData"));
    REQUIRE(contains_text(constant->output_schemas, "BuiltinUnitValue"));

    const auto* parameter_map = manifest.find_node("Builtin.ParameterMap");
    REQUIRE(parameter_map != nullptr);
    REQUIRE(contains_text(parameter_map->input_schemas, "BuiltinParameters"));
    REQUIRE(contains_text(parameter_map->output_schemas, "BuiltinParameters"));
    REQUIRE(contains_text(parameter_map->output_schemas, "BuiltinUnitValue"));

    auto type_registry = nodes::builtin_type_registry();
    REQUIRE(type_registry.find_type("builtin.parameters") != nullptr);
    REQUIRE(type_registry.find_type("builtin.unit_value.m") != nullptr);
    REQUIRE(type_registry.find_type("builtin.unit_value.km") != nullptr);

    auto direct_unit_connection = type_registry.check_connection("builtin.unit_value.m",
                                                                 "builtin.unit_value.km");
    REQUIRE_FALSE(direct_unit_connection.ok());

    const auto schemas = nodes::builtin_schemas();
    const auto has_schema = [&](std::string_view name) {
        return std::any_of(schemas.begin(), schemas.end(), [&](const schema::Schema& candidate) {
            return candidate.name == name;
        });
    };
    REQUIRE(has_schema("BuiltinValue"));
    REQUIRE(has_schema("BuiltinParameters"));
    REQUIRE(has_schema("BuiltinData"));
    REQUIRE(has_schema("BuiltinUnitValue"));
    REQUIRE(has_schema("BuiltinSinkSummary"));
    REQUIRE(std::any_of(schemas.begin(), schemas.end(), [](const schema::Schema& candidate) {
        return candidate.name == "BuiltinUnitValue" &&
               candidate.find_field("value") != nullptr &&
               candidate.find_field("unit") != nullptr &&
               schema::Schema::from_json(candidate.to_json()) == candidate;
    }));

    const auto pin_types = nodes::builtin_pin_types();
    REQUIRE(std::any_of(pin_types.begin(), pin_types.end(), [](const types::PinType& candidate) {
        return candidate.id == "builtin.data" && candidate.schema_id == "BuiltinData";
    }));
    REQUIRE(std::any_of(pin_types.begin(), pin_types.end(), [](const types::PinType& candidate) {
        return candidate.id == "builtin.sink_summary" && candidate.schema_id == "BuiltinSinkSummary";
    }));
    REQUIRE(std::any_of(pin_types.begin(), pin_types.end(), [](const types::PinType& candidate) {
        return candidate.id == "builtin.unit_value.km" &&
               candidate.schema_id == "BuiltinUnitValue" &&
               candidate.unit.unit_id == "km" &&
               candidate.unit.required;
    }));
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

TEST_CASE("Builtin nodes pass the minimum connectivity gate with provenance", "[unit][nodes][connectivity]") {
    TempDir temp;
    const auto output_path = temp.root / "minimum_connectivity.json";
    auto plan = compile_or_fail(builtin_min_connectivity_graph());

    nodes::BuiltinRuntimeOptions options;
    options.constant_payloads["raw_range"] = bytes(R"({"distance":1500.0,"distance_unit":"m"})");
    options.parameter_maps["map_to_unit_value"] = {
        {"distance", "value"},
        {"distance_unit", "unit"},
    };
    options.unit_targets["meters_to_km"] = "km";
    options.save_paths["save"] = output_path;

    std::vector<runtime::ExecutionEvent> events;
    runtime::RunContext context("run_builtin_min_connectivity", "builtin min connectivity");
    context.set_event_sink([&](const runtime::ExecutionEvent& event) {
        events.push_back(event);
    });

    const auto result = execute_or_collect(plan, options, context);
    INFO(diagnostics_text(context.diagnostic_sink().collect_all()));
    REQUIRE(result.all_succeeded);

    const auto saved = nlohmann::json::parse(file_text(output_path));
    REQUIRE(saved["value"].get<double>() == Catch::Approx(1.5));
    REQUIRE(saved["unit"].get<std::string>() == "km");

    auto mapped_payload = context.get_data("map_to_unit_value",
                                           "output",
                                           "BuiltinUnitValue",
                                           "builtin.unit_value.m");
    const auto mapped = nlohmann::json::parse(text(mapped_payload));
    REQUIRE(mapped["value"].get<double>() == Catch::Approx(1500.0));
    REQUIRE(mapped["unit"].get<std::string>() == "m");

    const auto* map_completed = find_event(events,
                                           runtime::ExecutionEvent::Type::kTaskCompleted,
                                           "map_to_unit_value");
    REQUIRE(map_completed != nullptr);
    REQUIRE(map_completed->run_id == "run_builtin_min_connectivity");
    REQUIRE(map_completed->graph_id == "builtin_min_connectivity");
    REQUIRE(map_completed->plan_id == plan.id);
    REQUIRE(map_completed->manifest_node_id == "Builtin.ParameterMap");
    REQUIRE(map_completed->schema_id == "BuiltinUnitValue");
    REQUIRE(map_completed->type_id == "builtin.unit_value.m");
    REQUIRE(map_completed->adapter_id.empty());
    REQUIRE(map_completed->dataset_mapping_id.empty());

    const auto* save_completed = find_event(events,
                                            runtime::ExecutionEvent::Type::kTaskCompleted,
                                            "save");
    REQUIRE(save_completed != nullptr);
    REQUIRE(save_completed->manifest_node_id == "Builtin.DataSave");
    REQUIRE(save_completed->schema_id == "BuiltinUnitValue");
    REQUIRE(save_completed->type_id == "builtin.unit_value.km");
}

TEST_CASE("Builtin workflow reports missing runtime executor without compiler failure", "[unit][nodes]") {
    auto plan = compile_or_fail(builtin_min_connectivity_graph());

    runtime::NodeExecutorRegistry empty_registry;
    runtime::DAGExecutor executor;
    executor.set_node_executor_registry(&empty_registry);

    std::vector<runtime::ExecutionEvent> events;
    runtime::RunContext context("run_builtin_missing_executor", "builtin missing executor");
    context.set_event_sink([&](const runtime::ExecutionEvent& event) {
        events.push_back(event);
    });

    const auto result = executor.execute(plan, context);
    const auto diagnostics = context.diagnostic_sink().collect_all();

    REQUIRE_FALSE(result.all_succeeded);
    REQUIRE(result.failed >= 1);
    REQUIRE(has_code(diagnostics, "OO-RUNTIME-EXECUTOR-001"));

    const auto* failed = find_event(events,
                                    runtime::ExecutionEvent::Type::kTaskFailed,
                                    "raw_range");
    REQUIRE(failed != nullptr);
    REQUIRE(failed->manifest_node_id == "Builtin.Constant");
    REQUIRE(failed->graph_id == "builtin_min_connectivity");
    REQUIRE(failed->plan_id == plan.id);
}

TEST_CASE("Builtin nodes reject pin schemas outside manifest contracts", "[unit][nodes]") {
    auto plan = compile_or_fail(parameter_map_unsupported_output_schema_graph());

    nodes::BuiltinRuntimeOptions options;
    options.constant_payloads["source"] = bytes(R"({"range_m":2500.0})");

    runtime::RunContext context("run_builtin_bad_schema", "builtin bad schema");
    const auto result = execute_or_collect(plan, options, context);

    const auto diagnostics = context.diagnostic_sink().collect_all();
    REQUIRE(result.failed == 1);
    REQUIRE(has_code(diagnostics, "OO-NODES-CONTRACT-005"));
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

TEST_CASE("Value control nodes emit typed value payloads and reject invalid enum values",
          "[unit][nodes][value_control]") {
    blueprint::Graph graph;
    graph.id = "builtin_value_controls";
    auto number = graph_node("freq", "Builtin.Value.Number");
    number.outputs.push_back(output_pin("value", "BuiltinValue", "builtin.value"));
    auto enum_node = graph_node("run_type", "Builtin.Value.Enum");
    enum_node.outputs.push_back(output_pin("value", "BuiltinValue", "builtin.value"));
    auto array = graph_node("ranges", "Builtin.Value.Array");
    array.outputs.push_back(output_pin("value", "BuiltinValue", "builtin.value"));
    graph.nodes = {number, enum_node, array};

    auto plan = compile_or_fail(graph);
    nodes::BuiltinRuntimeOptions options;
    options.constant_payloads["freq"] = bytes(R"({"value":50.0})");
    options.constant_payloads["run_type"] = bytes(R"({"value":"Ray","options":["Ray","CoherentTL"]})");
    options.constant_payloads["ranges"] = bytes(R"({"value":[100.0,200.0]})");

    runtime::RunContext context("run_value_controls", "value controls");
    auto result = execute_or_collect(plan, options, context);
    INFO(diagnostics_text(context.diagnostic_sink().collect_all()));
    REQUIRE(result.all_succeeded);

    auto freq = nlohmann::json::parse(text(context.get_data("freq", "value", "BuiltinValue", "builtin.value")));
    REQUIRE(freq["value"].get<double>() == Catch::Approx(50.0));
    auto run_type = nlohmann::json::parse(text(context.get_data("run_type", "value", "BuiltinValue", "builtin.value")));
    REQUIRE(run_type["value"].get<std::string>() == "Ray");

    options.constant_payloads["run_type"] = bytes(R"({"value":"Bad","options":["Ray","CoherentTL"]})");
    runtime::RunContext failure_context("run_value_control_bad_enum", "bad enum");
    result = execute_or_collect(plan, options, failure_context);
    const auto diagnostics = failure_context.diagnostic_sink().collect_all();
    REQUIRE(result.failed == 1);
    REQUIRE(has_code(diagnostics, "OO-NODES-VALUE-007"));
}

TEST_CASE("Sink nodes save JSON and emit summary payloads", "[unit][nodes][sink]") {
    TempDir temp;
    const auto output_path = temp.root / "sink.json";
    blueprint::Graph graph;
    graph.id = "builtin_sink_save_json";

    auto source = graph_node("source", "Builtin.Value.Json");
    source.outputs.push_back(output_pin("value", "BuiltinValue", "builtin.value"));
    auto save = graph_node("save", "Builtin.Sink.SaveJson");
    save.inputs.push_back(input_pin("data", "BuiltinValue", "builtin.value"));
    save.outputs.push_back(output_pin("summary", "BuiltinSinkSummary", "builtin.sink_summary"));

    graph.nodes = {source, save};
    graph.edges = {edge("e_source_save", "source", "value", "save", "data")};

    auto plan = compile_or_fail(graph);
    nodes::BuiltinRuntimeOptions options;
    options.constant_payloads["source"] = bytes(R"({"value":{"samples":[1,2,3]}})");
    options.save_paths["save"] = output_path;

    runtime::RunContext context("run_sink_save_json", "sink save json");
    const auto result = execute_or_collect(plan, options, context);
    INFO(diagnostics_text(context.diagnostic_sink().collect_all()));
    REQUIRE(result.all_succeeded);

    const auto saved = nlohmann::json::parse(file_text(output_path));
    REQUIRE(saved["value"]["samples"].size() == 3);
    const auto summary = nlohmann::json::parse(
        text(context.get_data("save", "summary", "BuiltinSinkSummary", "builtin.sink_summary")));
    REQUIRE(summary["kind"].get<std::string>() == "save_json");
    REQUIRE(summary["path"].get<std::string>().find("sink.json") != std::string::npos);
}

TEST_CASE("Value control field socket drives plugin payload field through declarative mapping",
          "[unit][nodes][field_binding]") {
    blueprint::Graph graph;
    graph.id = "builtin_value_to_plugin_field";

    auto freq = graph_node("freq", "Builtin.Value.Number");
    freq.outputs.push_back(output_pin("value", "BuiltinValue", "builtin.value"));

    auto consumer = graph_node("consumer", "PayloadConsumer");
    consumer.plugin_id = "example.consumer";
    consumer.inputs.push_back(input_pin("in", "vendor.consumer.v1", "m13.consumer"));
    consumer.outputs.push_back(output_pin("out", "vendor.consumer.output.v1", "m13.consumer.output"));

    auto e = edge("e_freq_consumer", "freq", "value", "consumer", "in");
    contracts::FieldBinding binding;
    binding.target_field = "bellhop_payload.freq";
    binding.source = contracts::BindingSource::upstream_field("freq", "value");
    e.field_bindings.push_back(std::move(binding));

    graph.nodes = {freq, consumer};
    graph.edges = {e};

    compiler::GraphCompiler compiler(nodes::builtin_type_registry());
    compiler::CompileOptions compile_options;
    compile_options.require_registered_pin_types = false;
    compile_options.enforce_domain_order = false;
    compile_options.require_external_input_adapters = false;
    compile_options.enforce_streaming_contracts = false;
    auto compiled = compiler.compile(graph, compile_options);
    INFO(diagnostics_text(compiled.diagnostics));
    REQUIRE(compiled.ok());
    REQUIRE(compiled.plan.has_value());
    REQUIRE(compiled.plan->edges[0].connection.resolution ==
            compiler::PlanConnectionResolution::kDeclarativeMapping);

    nodes::BuiltinRuntimeOptions options;
    options.constant_payloads["freq"] = bytes(R"({"value":75.0})");
    runtime::NodeExecutorRegistry registry;
    REQUIRE(nodes::install_builtin_node_executors(registry, options).ok());
    nlohmann::json consumer_input;
    REQUIRE(registry.register_executor("PayloadConsumer", [&](const compiler::PlanNode& node,
                                                              runtime::RunContext& context) {
        const auto payload = context.get_data(node.node_id, "in", "vendor.consumer.v1", "m13.consumer");
        consumer_input = nlohmann::json::parse(text(payload));
        context.put_data(node.node_id,
                         "out",
                         "vendor.consumer.output.v1",
                         "m13.consumer.output",
                         bytes(R"({"ok":true})"));
    }));

    runtime::DAGExecutor executor;
    executor.set_node_executor_registry(&registry);
    runtime::RunContext context("run_value_field_binding", "value field binding");
    const auto result = executor.execute(*compiled.plan, context);
    INFO(diagnostics_text(context.diagnostic_sink().collect_all()));
    REQUIRE(result.all_succeeded);
    REQUIRE(consumer_input["bellhop_payload"]["freq"].get<double>() == Catch::Approx(75.0));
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

TEST_CASE("Parameter nodes reject malformed payloads and empty mapping targets",
          "[unit][nodes][defensive]") {
    SECTION("ParameterMerge requires object payloads") {
        auto plan = compile_or_fail(parameter_merge_graph());
        nodes::BuiltinRuntimeOptions options;
        options.constant_payloads["left"] = bytes(R"([1,2])");
        options.constant_payloads["right"] = bytes(R"({"ok":true})");

        runtime::RunContext context("run_parameter_merge_bad_payload", "bad merge payload");
        const auto result = execute_or_collect(plan, options, context);

        REQUIRE(result.failed == 1);
        REQUIRE(has_code(context.diagnostic_sink().collect_all(), "OO-NODES-PARAM-002"));
    }

    SECTION("ParameterMap rejects empty target keys") {
        auto plan = compile_or_fail(parameter_map_graph());
        nodes::BuiltinRuntimeOptions options;
        options.constant_payloads["source"] = bytes(R"({"range_m":2500.0})");
        options.parameter_maps["map"] = {{"range_m", ""}};

        runtime::RunContext context("run_parameter_map_empty_target", "empty target");
        const auto result = execute_or_collect(plan, options, context);

        REQUIRE(result.failed == 1);
        REQUIRE(has_code(context.diagnostic_sink().collect_all(), "OO-NODES-MAP-003"));
    }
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

TEST_CASE("UnitConvert reports every payload and configuration failure class",
          "[unit][nodes][defensive]") {
    auto graph = unit_convert_save_graph();
    graph.nodes.pop_back();
    graph.edges.pop_back();
    auto plan = compile_or_fail(graph);

    auto run_case = [&](std::string payload,
                        std::string target_unit,
                        std::string expected_code,
                        std::string run_id) {
        nodes::BuiltinRuntimeOptions options;
        options.constant_payloads["constant_m"] = bytes(payload);
        if (!target_unit.empty()) options.unit_targets["meters_to_km"] = target_unit;

        runtime::RunContext context(std::move(run_id), "unit failure");
        const auto result = execute_or_collect(plan, options, context);

        INFO(diagnostics_text(context.diagnostic_sink().collect_all()));
        REQUIRE(result.failed == 1);
        REQUIRE(has_code(context.diagnostic_sink().collect_all(), expected_code));
    };

    run_case("{", "km", "OO-NODES-UNIT-001", "run_unit_bad_json");
    run_case(R"({"value":1})", "km", "OO-NODES-UNIT-002", "run_unit_missing_field");
    run_case(R"({"value":"bad","unit":"m"})", "km", "OO-NODES-UNIT-003", "run_unit_bad_type");
    run_case(R"({"value":1,"unit":"league"})", "km", "OO-NODES-UNIT-005", "run_unit_bad_source");
    run_case(R"({"value":1,"unit":"m"})", "", "OO-NODES-UNIT-006", "run_unit_no_target");
    run_case(R"({"value":1,"unit":"m"})", "league", "OO-NODES-UNIT-007", "run_unit_bad_target");
    run_case(R"({"value":1,"unit":"m"})", "m", "OO-NODES-UNIT-009", "run_unit_pin_mismatch");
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

TEST_CASE("DataLoad reports missing paths directories size limits and scalar JSON",
          "[unit][nodes][defensive]") {
    TempDir temp;
    auto plan = compile_or_fail(data_load_graph());
    nodes::BuiltinRuntimeOptions options;

    runtime::RunContext no_path("run_data_load_no_path", "no load path");
    auto result = execute_or_collect(plan, options, no_path);
    REQUIRE(result.failed == 1);
    REQUIRE(has_code(no_path.diagnostic_sink().collect_all(), "OO-NODES-LOAD-001"));

    options.load_paths["load"] = temp.root / "missing.json";
    runtime::RunContext missing("run_data_load_missing", "missing load file");
    result = execute_or_collect(plan, options, missing);
    REQUIRE(result.failed == 1);
    REQUIRE(has_code(missing.diagnostic_sink().collect_all(), "OO-NODES-LOAD-003"));

    options.load_paths["load"] = temp.root;
    runtime::RunContext directory("run_data_load_directory", "directory load path");
    result = execute_or_collect(plan, options, directory);
    REQUIRE(result.failed == 1);
    REQUIRE(has_code(directory.diagnostic_sink().collect_all(), "OO-NODES-LOAD-004"));

    const auto big_path = temp.root / "big.json";
    {
        std::ofstream out(big_path, std::ios::binary);
        out << R"({"payload":"too-large"})";
    }
    options.load_paths["load"] = big_path;
    options.max_payload_bytes = 2;
    runtime::RunContext too_large("run_data_load_too_large", "large load file");
    result = execute_or_collect(plan, options, too_large);
    REQUIRE(result.failed == 1);
    REQUIRE(has_code(too_large.diagnostic_sink().collect_all(), "OO-NODES-LOAD-005"));

    const auto scalar_path = temp.root / "scalar.json";
    {
        std::ofstream out(scalar_path, std::ios::binary);
        out << "42";
    }
    options.max_payload_bytes = 1024;
    options.load_paths["load"] = scalar_path;
    runtime::RunContext scalar("run_data_load_scalar", "scalar load payload");
    result = execute_or_collect(plan, options, scalar);
    REQUIRE(result.failed == 1);
    REQUIRE(has_code(scalar.diagnostic_sink().collect_all(), "OO-NODES-LOAD-009"));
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

TEST_CASE("DataSave reports missing unsafe parent and directory paths",
          "[unit][nodes][defensive]") {
    TempDir temp;
    blueprint::Graph graph;
    graph.id = "builtin_save_failures";
    auto constant = graph_node("constant", "Builtin.Constant");
    constant.outputs.push_back(output_pin("value", "BuiltinData", "builtin.data"));
    auto save = graph_node("save", "Builtin.DataSave");
    save.inputs.push_back(input_pin("data", "BuiltinData", "builtin.data"));
    graph.nodes = {constant, save};
    graph.edges = {edge("e_constant_save", "constant", "value", "save", "data")};
    auto plan = compile_or_fail(graph);

    nodes::BuiltinRuntimeOptions options;
    options.constant_payloads["constant"] = bytes(R"({"new":true})");

    runtime::RunContext no_path("run_save_no_path", "save no path");
    auto result = execute_or_collect(plan, options, no_path);
    REQUIRE(result.failed == 1);
    REQUIRE(has_code(no_path.diagnostic_sink().collect_all(), "OO-NODES-SAVE-001"));

    options.save_paths["save"] = temp.root / ".." / "unsafe.json";
    runtime::RunContext unsafe("run_save_unsafe", "save unsafe");
    result = execute_or_collect(plan, options, unsafe);
    REQUIRE(result.failed == 1);
    REQUIRE(has_code(unsafe.diagnostic_sink().collect_all(), "OO-NODES-SAVE-002"));

    options.save_paths["save"] = temp.root / "missing" / "out.json";
    runtime::RunContext missing_parent("run_save_missing_parent", "save missing parent");
    result = execute_or_collect(plan, options, missing_parent);
    REQUIRE(result.failed == 1);
    REQUIRE(has_code(missing_parent.diagnostic_sink().collect_all(), "OO-NODES-SAVE-003"));

    options.save_paths["save"] = temp.root;
    options.allow_output_overwrite = true;
    runtime::RunContext directory("run_save_directory", "save directory");
    result = execute_or_collect(plan, options, directory);
    REQUIRE(result.failed == 1);
    REQUIRE(has_code(directory.diagnostic_sink().collect_all(), "OO-NODES-SAVE-005"));
}

TEST_CASE("DataSave can overwrite when explicitly allowed", "[unit][nodes]") {
    TempDir temp;
    const auto output_path = temp.root / "existing.json";
    {
        std::ofstream out(output_path, std::ios::binary);
        out << R"({"old":true})";
    }

    blueprint::Graph graph;
    graph.id = "builtin_save_overwrite_allowed";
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
    options.allow_output_overwrite = true;

    runtime::RunContext context("run_save_overwrite_allowed", "save overwrite allowed");
    const auto result = execute_or_collect(plan, options, context);

    INFO(diagnostics_text(context.diagnostic_sink().collect_all()));
    REQUIRE(result.all_succeeded);
    REQUIRE(nlohmann::json::parse(file_text(output_path))["new"].get<bool>());
}
