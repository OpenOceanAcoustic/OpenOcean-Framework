#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <map>
#include <mutex>
#include <nlohmann/json.hpp>
#include <numeric>
#include <stdexcept>
#include <string>
#include <vector>

#include "openocean/api/runner.hpp"
#include "openocean/compiler/blueprint_program_compiler.hpp"
#include "openocean/compiler/execution_plan_validator.hpp"
#include "openocean/runtime/hybrid_token_executor.hpp"

using namespace openocean;
using namespace openocean::blueprint;
using namespace openocean::compiler;

namespace {
// Bounded reference domain: integer straight-line actions, Boolean selection,
// FIFO Sequence direct successors, Cartesian products of finite loops, and
// nested pure identity calls. Expected results use arithmetic/list operations,
// not a copy of the production token scheduler or compiler analyses.
constexpr const char* kSchema = "test.reference.value.v1";

Pin exec_pin(std::string id, PinDirection direction) {
    Pin pin;
    pin.id = std::move(id);
    pin.direction = direction;
    pin.kind = PinKind::kExec;
    return pin;
}
Pin data_pin(std::string id, PinDirection direction, std::string type = "json") {
    Pin pin;
    pin.id = std::move(id);
    pin.direction = direction;
    pin.kind = PinKind::kData;
    pin.schema_id = kSchema;
    pin.type_id = std::move(type);
    return pin;
}
Node control(std::string id, ControlNodeKind kind) {
    Node node;
    node.id = std::move(id);
    node.manifest_node_id = "Flow." + std::string(to_string(kind));
    node.plugin_id = "openocean.flow";
    node.control.kind = kind;
    node.activation_mode = NodeActivationMode::kExecAction;
    node.inputs = {exec_pin("in", PinDirection::kInput)};
    node.outputs = {exec_pin("out", PinDirection::kOutput)};
    return node;
}
Node action(std::string id) {
    auto node = control(std::move(id), ControlNodeKind::kNone);
    node.plugin_id = "test.reference";
    node.manifest_node_id = "Test.Reference";
    node.outputs.front().exec = {"done", ExecOutcomeClass::kSuccess, true};
    node.outputs.front().id = "done";
    auto failure = exec_pin("failed", PinDirection::kOutput);
    failure.exec.outcome_id = "failed";
    failure.exec.outcome_class = ExecOutcomeClass::kFailure;
    node.outputs.push_back(failure);
    node.outputs.push_back(data_pin("value", PinDirection::kOutput));
    return node;
}
Node constant(std::string id, std::string type = "json") {
    auto node = action(std::move(id));
    node.activation_mode = NodeActivationMode::kPureData;
    node.inputs.clear();
    node.outputs = {data_pin("value", PinDirection::kOutput, std::move(type))};
    return node;
}
Edge edge(std::string id, std::string from, std::string out, std::string to, std::string in,
          EdgeKind kind = EdgeKind::kExec) {
    Edge value;
    value.id = std::move(id);
    value.from_node_id = std::move(from);
    value.from_pin_id = std::move(out);
    value.to_node_id = std::move(to);
    value.to_pin_id = std::move(in);
    value.kind = kind;
    return value;
}
CompileOptions options() {
    CompileOptions value;
    value.require_registered_pin_types = false;
    value.require_external_input_adapters = false;
    value.enforce_streaming_contracts = false;
    value.enforce_payload_contracts = true;
    contracts::PayloadSchema schema;
    schema.schema_id = kSchema;
    schema.schema_version = "1";
    value.payload_schemas.push_back(schema);
    return value;
}
Graph base() {
    Graph graph;
    graph.id = "reference";
    graph.execution_model = GraphExecutionModel::kHybridToken;
    auto entry = control("entry", ControlNodeKind::kEntry);
    entry.inputs.clear();
    graph.nodes.push_back(entry);
    return graph;
}
void sequence(Graph& graph, std::string id, unsigned count) {
    graph.nodes.push_back(control(id, ControlNodeKind::kSequence));
    for (unsigned i = 0; i < count; ++i) {
        const auto name = id + std::to_string(i);
        auto node = action(name);
        if (i > 0) node.inputs.push_back(data_pin("previous", PinDirection::kInput));
        graph.nodes.push_back(node);
        graph.edges.push_back(edge(id + "." + std::to_string(i), id, "out", name, "in"));
        if (i > 0)
            graph.edges.push_back(edge(name + ".data", id + std::to_string(i - 1), "value", name,
                                       "previous", EdgeKind::kData));
    }
}
Graph sequence_graph(unsigned count) {
    auto graph = base();
    sequence(graph, "sequence", count);
    graph.edges.push_back(edge("start", "entry", "out", "sequence", "in"));
    return graph;
}
std::vector<int> execute(const Graph& graph,
                         const std::map<std::string, nlohmann::json>& constants = {}) {
    const auto compiled = GraphCompiler{}.compile(Graph::from_json(graph.to_json()), options());
    for (const auto& diagnostic : compiled.diagnostics)
        INFO(diagnostic.code << ": " << diagnostic.message);
    REQUIRE(compiled.ok());
    // Exercise the same persisted-plan validation used by untrusted consumers.
    const auto plan = nlohmann::json(*compiled.plan).get<ExecutionPlan>();
    for (const auto& diagnostic : validate_execution_plan(plan)) {
        INFO(diagnostic.code << ": " << diagnostic.message);
        REQUIRE(diagnostic.severity != diagnostics::Severity::kError);
    }
    std::vector<int> observed;
    runtime::NodeExecutorRegistry registry;
    REQUIRE(registry.register_executor("Test.Reference", [&](const PlanNode& node,
                                                             runtime::RunContext& context) {
        nlohmann::json value;
        if (const auto found = constants.find(node.node_id); found != constants.end())
            value = found->second;
        else {
            int result = 1;
            for (const auto& pin : node.inputs) {
                if (pin.kind != PinKind::kData) continue;
                const auto bytes =
                    context.get_data(node.node_id, pin.pin_id, pin.schema_id, pin.type_id);
                const auto number = nlohmann::json::parse(bytes.begin(), bytes.end()).get<int>();
                if (pin.pin_id == "outer")
                    result += 10 * number;
                else
                    result += number;
            }
            value = result;
            observed.push_back(result);
        }
        const auto encoded = value.dump();
        const auto output =
            std::find_if(node.outputs.begin(), node.outputs.end(),
                         [](const auto& pin) { return pin.kind == PinKind::kData; });
        if (output == node.outputs.end())
            throw std::runtime_error("reference action has no output");
        context.put_data(node.node_id, output->pin_id, output->schema_id, output->type_id,
                         {encoded.begin(), encoded.end()});
    }));
    runtime::RunContext context("reference-run", "reference");
    std::string errors;
    context.set_event_sink([&](const auto& event) {
        if (!event.message.empty()) errors += event.message + "\n";
    });
    runtime::HybridTokenExecutor executor(&registry, nullptr);
    const auto result = executor.execute(plan, context);
    for (const auto& diagnostic : context.diagnostic_sink().collect_all())
        errors += diagnostic.message + "\n";
    INFO(errors);
    REQUIRE(result.all_succeeded);
    return observed;
}
bool unavailable(const Graph& graph) {
    const auto compiled = GraphCompiler{}.compile(graph, options());
    return !compiled.ok() && std::any_of(compiled.diagnostics.begin(), compiled.diagnostics.end(),
                                         [](const auto& diagnostic) {
                                             return diagnostic.code == "OO-COMPILER-HYBRID-012";
                                         });
}
Node loop(std::string id) {
    auto node = control(std::move(id), ControlNodeKind::kForEach);
    node.control.max_iterations = 8;
    node.control.max_elapsed_ms = 1000;
    node.control.parameter_pin_id = "items";
    node.control.body_entry_pin_id = "body";
    node.inputs.push_back(exec_pin("continue", PinDirection::kInput));
    node.inputs.push_back(data_pin("items", PinDirection::kInput));
    node.outputs = {
        exec_pin("body", PinDirection::kOutput), exec_pin("completed", PinDirection::kOutput),
        data_pin("index", PinDirection::kOutput, "int64"), data_pin("item", PinDirection::kOutput)};
    return node;
}
Graph nested_loop_graph() {
    auto graph = base();
    graph.nodes.push_back(loop("outer"));
    graph.nodes.push_back(loop("inner"));
    graph.nodes.push_back(constant("outer_items"));
    graph.nodes.push_back(constant("inner_items"));
    auto emit = action("emit");
    emit.inputs.push_back(data_pin("outer", PinDirection::kInput, "int64"));
    emit.inputs.push_back(data_pin("inner", PinDirection::kInput, "int64"));
    graph.nodes.push_back(emit);
    graph.nodes.push_back(control("inner_next", ControlNodeKind::kContinue));
    graph.nodes.push_back(control("outer_next", ControlNodeKind::kContinue));
    auto done = control("return", ControlNodeKind::kReturn);
    done.outputs.clear();
    graph.nodes.push_back(done);
    graph.edges = {edge("start", "entry", "out", "outer", "in"),
                   edge("outer_body", "outer", "body", "inner", "in"),
                   edge("inner_body", "inner", "body", "emit", "in"),
                   edge("emit_next", "emit", "done", "inner_next", "in"),
                   edge("inner_back", "inner_next", "out", "inner", "continue"),
                   edge("inner_done", "inner", "completed", "outer_next", "in"),
                   edge("outer_back", "outer_next", "out", "outer", "continue"),
                   edge("done", "outer", "completed", "return", "in"),
                   edge("outer_data", "outer_items", "value", "outer", "items", EdgeKind::kData),
                   edge("inner_data", "inner_items", "value", "inner", "items", EdgeKind::kData),
                   edge("outer_index", "outer", "index", "emit", "outer", EdgeKind::kData),
                   edge("inner_index", "inner", "index", "emit", "inner", EdgeKind::kData)};
    return graph;
}
}  // namespace

TEST_CASE("Reference model agrees with Sequence prefix sums and storage permutations",
          "[compiler][runtime][reference][property]") {
    for (unsigned length = 1; length <= 5; ++length) {
        auto graph = sequence_graph(length);
        std::vector<int> expected(length);
        std::iota(expected.begin(), expected.end(), 1);
        for (int permutation = 0; permutation < 3; ++permutation) {
            CAPTURE(length, permutation);
            CHECK(execute(graph) == expected);
            std::reverse(graph.edges.begin(), graph.edges.end());
            std::rotate(graph.nodes.begin(), graph.nodes.begin() + 1, graph.nodes.end());
            if (permutation == 1) {
                for (auto& node : graph.nodes) node.id = "renamed_" + node.id;
                for (auto& connection : graph.edges) {
                    connection.from_node_id = "renamed_" + connection.from_node_id;
                    connection.to_node_id = "renamed_" + connection.to_node_id;
                }
            }
        }
    }
}

TEST_CASE("Sequence availability respects activation order and failure routing",
          "[compiler][reference][defensive]") {
    auto graph = sequence_graph(2);
    SECTION("a later sibling cannot produce an earlier sibling input") {
        graph.edges[0].id = "z-late";
        CHECK(unavailable(graph));
    }
    SECTION("a predecessor subtree is not completed before the next sibling") {
        auto child = action("child");
        graph.nodes.push_back(child);
        graph.edges.push_back(edge("child_start", "sequence0", "done", "child", "in"));
        for (auto& connection : graph.edges)
            if (connection.kind == EdgeKind::kData) connection.from_node_id = "child";
        CHECK(unavailable(graph));
    }
    SECTION("recovery does not publish failed action outputs to queued siblings") {
        graph.nodes.push_back(action("recover"));
        graph.edges.push_back(edge("recover", "sequence0", "failed", "recover", "in"));
        CHECK(unavailable(graph));
    }
    SECTION("failure control dominance does not imply data production") {
        auto failure = base();
        auto producer = action("producer"), consumer = action("consumer");
        consumer.inputs.push_back(data_pin("previous", PinDirection::kInput));
        failure.nodes.push_back(producer);
        failure.nodes.push_back(consumer);
        failure.edges = {
            edge("start", "entry", "out", "producer", "in"),
            edge("failure", "producer", "failed", "consumer", "in"),
            edge("data", "producer", "value", "consumer", "previous", EdgeKind::kData)};
        CHECK(unavailable(failure));
    }
}

TEST_CASE("Reference Boolean selection composes with ordered Sequence actions",
          "[compiler][runtime][reference][property]") {
    for (const bool condition : {false, true})
        for (unsigned length = 1; length <= 4; ++length) {
            auto graph = base();
            auto branch = control("branch", ControlNodeKind::kIf);
            branch.control.condition_pin_id = "condition";
            branch.inputs.push_back(data_pin("condition", PinDirection::kInput, "bool"));
            branch.outputs = {exec_pin("then", PinDirection::kOutput),
                              exec_pin("else", PinDirection::kOutput)};
            graph.nodes.push_back(branch);
            graph.nodes.push_back(constant("condition", "bool"));
            sequence(graph, "then", length);
            sequence(graph, "else", length + 1);
            graph.edges.push_back(edge("start", "entry", "out", "branch", "in"));
            graph.edges.push_back(edge("then", "branch", "then", "then", "in"));
            graph.edges.push_back(edge("else", "branch", "else", "else", "in"));
            graph.edges.push_back(
                edge("condition", "condition", "value", "branch", "condition", EdgeKind::kData));
            std::vector<int> expected(condition ? length : length + 1);
            std::iota(expected.begin(), expected.end(), 1);
            CHECK(execute(graph, {{"condition", condition}}) == expected);
        }
}

TEST_CASE("Reference Cartesian product agrees with nested finite loops",
          "[compiler][runtime][reference][property]") {
    for (int outer = 0; outer <= 3; ++outer)
        for (int inner = 0; inner <= 3; ++inner) {
            std::vector<int> a(static_cast<std::size_t>(outer)), b(static_cast<std::size_t>(inner)),
                expected;
            std::iota(a.begin(), a.end(), 0);
            std::iota(b.begin(), b.end(), 0);
            for (const int x : a)
                for (const int y : b) expected.push_back(1 + 10 * x + y);
            CAPTURE(outer, inner);
            CHECK(execute(nested_loop_graph(), {{"outer_items", a}, {"inner_items", b}}) ==
                  expected);
        }
}

namespace {
project::AssetId asset_id(unsigned index) {
    const auto digit = std::to_string(index);
    return project::AssetId::parse(digit + "1111111-1111-4111-8111-111111111111").value();
}
Node language_node(std::string name, LanguageNodeKind kind) {
    Node node;
    node.id = std::move(name);
    node.manifest_node_id = "Builtin.Language";
    node.plugin_id = "openocean.language";
    node.language.kind = kind;
    node.activation_mode = NodeActivationMode::kPureData;
    return node;
}
using Assets = std::map<project::AssetId, project::BlueprintAsset>;
Assets identity_assets(unsigned depth, bool recursive = false, bool diamond = false) {
    Assets assets;
    for (unsigned level = 0; level <= depth; ++level) {
        project::BlueprintAsset asset;
        asset.asset_id = asset_id(level + 1);
        asset.asset_type = level == 0 ? "workflow_blueprint" : "function_blueprint";
        asset.display_name = "identity";
        Graph graph;
        graph.id = asset.asset_id.value();
        const bool calls_child = level < depth || recursive;
        auto entry =
            level == 0 ? constant("source") : language_node("entry", LanguageNodeKind::kEntry);
        entry.outputs = {data_pin("value", PinDirection::kOutput)};
        auto done = language_node("return", LanguageNodeKind::kReturn);
        if (level == 0) {
            done.manifest_node_id = "Test.Capture";
            done.language.kind = LanguageNodeKind::kNone;
        }
        done.inputs = {data_pin("result", PinDirection::kInput)};
        graph.nodes = {entry, done};
        if (calls_child) {
            auto call = language_node("call", LanguageNodeKind::kCall);
            const auto child = asset_id(level < depth ? level + 2 : level + 1);
            call.language.target_asset_id = child.value();
            call.inputs = {data_pin("value", PinDirection::kInput)};
            call.outputs = {data_pin("result", PinDirection::kOutput)};
            graph.nodes.push_back(call);
            graph.edges = {edge("argument", entry.id, "value", "call", "value", EdgeKind::kData),
                           edge("result", "call", "result", "return", "result", EdgeKind::kData)};
            asset.dependencies.push_back({child, std::string("function_blueprint"), std::nullopt});
        } else
            graph.edges = {
                edge("identity", entry.id, "value", "return", "result", EdgeKind::kData)};
        if (level == 0 && diamond) {
            auto duplicate_call = graph.nodes.back();
            duplicate_call.id = "second_call";
            auto duplicate_capture = done;
            duplicate_capture.id = "second_capture";
            graph.nodes.push_back(duplicate_call);
            graph.nodes.push_back(duplicate_capture);
            graph.edges.push_back(edge("second_argument", entry.id, "value", "second_call", "value",
                                       EdgeKind::kData));
            graph.edges.push_back(edge("second_result", "second_call", "result", "second_capture",
                                       "result", EdgeKind::kData));
        }
        auto document = BlueprintDocument::from_graph(graph);
        REQUIRE(document.ok());
        asset.document = std::move(document).value();
        if (level > 0) {
            asset.language.callable.kind = CallableKind::kPureFunction;
            asset.language.callable.signature_id = asset.asset_id.value();
            asset.language.callable.parameters = {{.id = "value",
                                                   .direction = FunctionParameterDirection::kInput,
                                                   .schema_id = kSchema,
                                                   .type_id = "json",
                                                   .required = true,
                                                   .default_value = std::nullopt},
                                                  {.id = "result",
                                                   .direction = FunctionParameterDirection::kOutput,
                                                   .schema_id = kSchema,
                                                   .type_id = "json",
                                                   .required = true,
                                                   .default_value = std::nullopt}};
        }
        assets.emplace(asset.asset_id, std::move(asset));
    }
    return assets;
}
ProgramCompileResult compile_assets(const Assets& assets, std::map<std::string, unsigned>& loads) {
    project::AssetRegistry registry;
    for (const auto& [id, asset] : assets) {
        project::AssetRegistryEntry entry;
        entry.asset_id = id;
        entry.asset_type = asset.asset_type;
        entry.relative_path = "Assets/Blueprints/" + id.value() + ".oobp.json";
        entry.document_digest = asset.document.content_digest;
        entry.revision = asset.document.revision;
        for (const auto& dependency : asset.dependencies)
            entry.dependencies.push_back(dependency.asset_id);
        REQUIRE(registry.insert(std::move(entry)).ok());
    }
    return BlueprintProgramCompiler{}.compile(
        assets.at(asset_id(1)), registry,
        [&](const auto& id) -> Result<project::BlueprintAsset> {
            ++loads[id.value()];
            if (const auto found = assets.find(id); found != assets.end())
                return Result<project::BlueprintAsset>::Ok(found->second);
            return Result<project::BlueprintAsset>::Error(ErrorCode::kFileNotFound,
                                                          "missing reference asset");
        },
        options());
}
}  // namespace

TEST_CASE("Reference identity composition agrees with compiled nested call execution",
          "[compiler][runtime][reference][nested]") {
    for (const bool diamond : {false, true})
        for (unsigned depth = 1; depth <= 3; ++depth) {
            std::map<std::string, unsigned> loads;
            const auto compiled = compile_assets(identity_assets(depth, false, diamond), loads);
            for (const auto& diagnostic : compiled.diagnostics)
                INFO(diagnostic.code << ": " << diagnostic.message);
            REQUIRE(compiled.ok());
            CHECK(compiled.plan->language.callables.size() == depth);
            for (const auto& [_, count] : loads) CHECK(count == 1);
            for (const int argument : {-3, 0, 7}) {
                std::vector<int> captured;
                std::mutex captured_mutex;
                runtime::NodeExecutorRegistry registry;
                REQUIRE(registry.register_executor(
                    "Test.Reference",
                    [argument](const PlanNode& node, runtime::RunContext& context) {
                        const auto text = std::to_string(argument);
                        context.put_data(node.node_id, "value", kSchema, "json",
                                         {text.begin(), text.end()});
                    }));
                REQUIRE(registry.register_executor(
                    "Test.Capture", [&](const PlanNode& node, runtime::RunContext& context) {
                        const auto value =
                            context.get_data(node.node_id, "result", kSchema, "json");
                        const auto decoded =
                            nlohmann::json::parse(value.begin(), value.end()).get<int>();
                        std::lock_guard lock(captured_mutex);
                        captured.push_back(decoded);
                    }));
                api::RunnerRequest request;
                request.precompiled_plan = *compiled.plan;
                request.run_id =
                    "reference-nested-" + std::to_string(depth) + "-" + std::to_string(argument);
                request.workflow_name = "reference";
                request.node_executors = &registry;
                std::string errors;
                request.event_sink = [&](const auto& event) {
                    if (!event.message.empty()) errors += event.message + "\n";
                };
                const auto result = api::Runner{}.run(request);
                for (const auto& diagnostic : result.diagnostics)
                    errors += diagnostic.message + "\n";
                INFO(errors);
                for (const auto& diagnostic : result.diagnostics)
                    INFO(diagnostic.code << ": " << diagnostic.message);
                REQUIRE(result.ok());
                CHECK(captured == std::vector<int>(diamond ? 2U : 1U, argument));
            }
        }
}

TEST_CASE("Reference call graph mutations are refused before execution",
          "[compiler][reference][nested][defensive]") {
    for (unsigned depth = 1; depth <= 3; ++depth) {
        std::map<std::string, unsigned> loads;
        const auto recursive = compile_assets(identity_assets(depth, true), loads);
        REQUIRE_FALSE(recursive.ok());
        CHECK_FALSE(recursive.diagnostics.empty());
        auto missing = identity_assets(depth);
        missing.erase(asset_id(depth + 1));
        loads.clear();
        const auto unresolved = compile_assets(missing, loads);
        REQUIRE_FALSE(unresolved.ok());
        CHECK_FALSE(unresolved.diagnostics.empty());
    }
}

TEST_CASE("Pure callable rejects an effectful plugin node",
          "[compiler][reference][nested][purity]") {
    auto assets = identity_assets(1);
    auto& pure = assets.at(asset_id(2));
    pure.document.graph.nodes.push_back(action("effect"));
    REQUIRE(pure.document.refresh_content_digest().ok());
    std::map<std::string, unsigned> loads;
    const auto compiled = compile_assets(assets, loads);
    REQUIRE_FALSE(compiled.ok());
    CHECK(std::any_of(compiled.diagnostics.begin(), compiled.diagnostics.end(),
                      [](const auto& diagnostic) {
                          return diagnostic.code == "OO-LANGUAGE-PURITY-002";
                      }));
}

TEST_CASE("Reference graph mutations reject undefined branches and malformed structure",
          "[compiler][reference][defensive]") {
    SECTION("mutually exclusive branches cannot exchange produced values") {
        auto graph = sequence_graph(2);
        auto* branch = graph.find_node("sequence");
        branch->control.kind = ControlNodeKind::kIf;
        branch->control.condition_pin_id = "condition";
        branch->inputs.push_back(data_pin("condition", PinDirection::kInput, "bool"));
        branch->outputs = {exec_pin("then", PinDirection::kOutput),
                           exec_pin("else", PinDirection::kOutput)};
        graph.nodes.push_back(constant("condition", "bool"));
        for (auto& connection : graph.edges) {
            if (connection.from_node_id == "sequence")
                connection.from_pin_id = connection.to_node_id == "sequence0" ? "then" : "else";
        }
        graph.edges.push_back(
            edge("condition", "condition", "value", "sequence", "condition", EdgeKind::kData));
        CHECK(unavailable(graph));
    }
    for (unsigned mutation = 0; mutation < 4; ++mutation) {
        auto graph = nested_loop_graph();
        if (mutation == 0) graph.nodes.back().id = graph.nodes.front().id;
        if (mutation == 1) graph.edges.front().to_node_id = "missing";
        if (mutation == 2) graph.find_node("outer")->control.max_iterations = 0;
        if (mutation == 3) graph.find_node("inner")->control.max_elapsed_ms = 0;
        const auto result = GraphCompiler{}.compile(graph, options());
        CAPTURE(mutation);
        CHECK_FALSE(result.ok());
        CHECK_FALSE(result.diagnostics.empty());
    }
}

TEST_CASE("Enumerated Sequence dependency mutations match the strict-before reference relation",
          "[compiler][runtime][reference][property]") {
    for (unsigned count = 2; count <= 5; ++count)
        for (unsigned source = 0; source < count; ++source)
            for (unsigned consumer = 0; consumer < count; ++consumer) {
                if (source == consumer) continue;
                auto graph = sequence_graph(count);
                std::erase_if(graph.edges, [](const auto& connection) {
                    return connection.kind == EdgeKind::kData;
                });
                for (auto& node : graph.nodes)
                    std::erase_if(node.inputs,
                                  [](const auto& pin) { return pin.kind == PinKind::kData; });
                const auto target = "sequence" + std::to_string(consumer);
                graph.find_node(target)->inputs.push_back(
                    data_pin("previous", PinDirection::kInput));
                graph.edges.push_back(edge("reference-dependency",
                                           "sequence" + std::to_string(source), "value", target,
                                           "previous", EdgeKind::kData));
                const bool reference_safe = source < consumer;
                CAPTURE(count, source, consumer);
                CHECK(GraphCompiler{}.compile(graph, options()).ok() == reference_safe);
                if (reference_safe) {
                    std::vector<int> expected(count, 1);
                    expected[consumer] = 2;
                    CHECK(execute(graph) == expected);
                } else
                    CHECK(unavailable(graph));
            }
}
