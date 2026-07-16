#include "openocean/runtime/blueprint_language_runtime.hpp"
#include "openocean/cache/cache_store.hpp"
#include "openocean/debug/debug_controller.hpp"

#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <chrono>
#include <thread>

namespace {
using namespace openocean;

compiler::PlanPinContract pin(std::string id) {
    compiler::PlanPinContract value;
    value.pin_id = std::move(id);
    value.schema_id = "bytes.v1";
    value.type_id = "bytes";
    return value;
}

compiler::PlanEdge edge(std::string id, std::string from, std::string from_pin,
                        std::string to, std::string to_pin) {
    compiler::PlanEdge value;
    value.edge_id = std::move(id); value.from_node_id = std::move(from);
    value.from_pin_id = std::move(from_pin); value.to_node_id = std::move(to);
    value.to_pin_id = std::move(to_pin); value.kind = blueprint::EdgeKind::kData;
    value.schema_id = "bytes.v1"; value.from_type_id = "bytes"; value.to_type_id = "bytes";
    value.connection.resolution = compiler::PlanConnectionResolution::kDirectBinding;
    value.connection.upstream_schema_id = "bytes.v1";
    value.connection.downstream_schema_id = "bytes.v1";
    return value;
}

compiler::CompiledCallable identity_callable(std::string asset_id) {
    compiler::CompiledCallable callable;
    callable.asset_id = std::move(asset_id);
    callable.asset_digest = "identity-digest";
    callable.signature.kind = blueprint::CallableKind::kPureFunction;
    callable.signature.signature_id = "identity";
    callable.signature.parameters = {
        {.id="value",.direction=blueprint::FunctionParameterDirection::kInput,
         .schema_id="bytes.v1",.type_id="bytes",.required=true,.default_value=std::nullopt},
        {.id="result",.direction=blueprint::FunctionParameterDirection::kOutput,
         .schema_id="bytes.v1",.type_id="bytes",.required=true,.default_value=std::nullopt}};
    compiler::PlanNode entry;
    entry.node_id="entry";entry.manifest_node_id="Builtin.Language";
    entry.language.kind=blueprint::LanguageNodeKind::kEntry;entry.outputs.push_back(pin("value"));
    compiler::PlanNode ret;
    ret.node_id="return";ret.manifest_node_id="Builtin.Language";
    ret.language.kind=blueprint::LanguageNodeKind::kReturn;ret.inputs.push_back(pin("result"));
    callable.nodes={entry,ret};callable.edges={edge("pass","entry","value","return","result")};
    callable.topological_order={"entry","return"};
    return callable;
}
}  // namespace

TEST_CASE("language runtime publishes typed return values from an isolated frame",
          "[language][runtime][unit]") {
    compiler::LanguageProgram program;
    program.root_asset_id="root";program.digest="program";
    program.callables.push_back(identity_callable("identity"));
    runtime::NodeExecutorRegistry executors;
    runtime::LanguageStateStore state;
    runtime::RunContext context("language-run","language");
    runtime::BlueprintLanguageRuntime language(program, executors, nullptr, state);
    const auto result = language.invoke("identity", "root/call.identity",
                                        {{"value", {1,2,3}}}, context);
    REQUIRE(result.ok());
    CHECK(result.value().outputs.at("result") == runtime::RunContext::DataPayload{1,2,3});
    CHECK(result.value().frame_id == "root/call.identity#0");
}

TEST_CASE("composite callable maps public ports to isolated internal pins",
          "[language][runtime][composite]") {
    auto callable = identity_callable("composite-identity");
    callable.signature.kind = blueprint::CallableKind::kProcedure;
    callable.public_bindings = {
        {.public_pin_id = "external_input",
         .direction = blueprint::PinDirection::kInput,
         .kind = blueprint::PinKind::kData,
         .schema_id = "bytes.v1",
         .type_id = "bytes",
         .internal_node_id = "entry",
         .internal_pin_id = "value",
         .field_path = ""},
        {.public_pin_id = "external_output",
         .direction = blueprint::PinDirection::kOutput,
         .kind = blueprint::PinKind::kData,
         .schema_id = "bytes.v1",
         .type_id = "bytes",
         .internal_node_id = "return",
         .internal_pin_id = "result",
         .field_path = ""},
    };
    compiler::LanguageProgram program;
    program.root_asset_id = "root";
    program.digest = "composite-program";
    program.callables.push_back(std::move(callable));
    runtime::NodeExecutorRegistry executors;
    runtime::LanguageStateStore state;
    runtime::RunContext context("composite-language", "language");
    runtime::BlueprintLanguageRuntime language(program, executors, nullptr, state);
    const auto result = language.invoke(
        "composite-identity", "root/composite", {{"external_input", {7, 8, 9}}},
        context);
    REQUIRE(result.ok());
    REQUIRE(result.value().outputs.contains("external_output"));
    CHECK(result.value().outputs.at("external_output") ==
          runtime::RunContext::DataPayload{7, 8, 9});
    CHECK_FALSE(result.value().outputs.contains("result"));
}

TEST_CASE("composite callable preserves hybrid token control flow inside its call frame",
          "[language][runtime][composite][hybrid]") {
    compiler::CompiledCallable callable;
    callable.asset_id = "hybrid-composite";
    callable.asset_digest = "hybrid-digest";
    callable.signature.kind = blueprint::CallableKind::kProcedure;
    callable.signature.signature_id = "hybrid-composite";
    callable.execution_model = blueprint::GraphExecutionModel::kHybridToken;

    compiler::PlanNode entry;
    entry.node_id = "entry";
    entry.manifest_node_id = "Flow.Entry";
    entry.control.kind = blueprint::ControlNodeKind::kEntry;
    auto entry_exec = pin("out");
    entry_exec.kind = blueprint::PinKind::kExec;
    entry_exec.schema_id.clear();
    entry_exec.type_id.clear();
    entry.outputs = {entry_exec, pin("value")};

    compiler::PlanNode action;
    action.node_id = "action";
    action.manifest_node_id = "test.hybrid.copy";
    auto action_in = entry_exec;
    action_in.pin_id = "in";
    action.inputs = {action_in, pin("value")};
    action.outputs = {entry_exec, pin("result")};

    compiler::PlanNode ret;
    ret.node_id = "return";
    ret.manifest_node_id = "Flow.Return";
    ret.control.kind = blueprint::ControlNodeKind::kReturn;
    ret.inputs = {action_in, pin("result")};

    auto input_edge = edge("entry-value", "entry", "value", "action", "value");
    auto output_edge = edge("action-result", "action", "result", "return", "result");
    callable.nodes = {entry, action, ret};
    callable.edges = {input_edge, output_edge};
    callable.topological_order = {"entry", "action", "return"};
    callable.control_flow.entry_node_id = "entry";
    callable.control_flow.successors = {
        {.edge_id = "entry-action", .source_node_id = "entry",
         .source_pin_id = "out", .target_node_id = "action",
         .target_pin_id = "in"},
        {.edge_id = "action-return", .source_node_id = "action",
         .source_pin_id = "out", .target_node_id = "return",
         .target_pin_id = "in"},
    };
    callable.public_bindings = {
        {.public_pin_id = "input", .direction = blueprint::PinDirection::kInput,
         .kind = blueprint::PinKind::kData, .schema_id = "bytes.v1",
         .type_id = "bytes", .internal_node_id = "entry",
         .internal_pin_id = "value", .field_path = ""},
        {.public_pin_id = "output", .direction = blueprint::PinDirection::kOutput,
         .kind = blueprint::PinKind::kData, .schema_id = "bytes.v1",
         .type_id = "bytes", .internal_node_id = "return",
         .internal_pin_id = "result", .field_path = ""},
    };

    compiler::LanguageProgram program;
    program.root_asset_id = "root";
    program.digest = "hybrid-program";
    program.callables.push_back(std::move(callable));
    runtime::NodeExecutorRegistry executors;
    REQUIRE(executors.register_executor(
        "test.hybrid.copy", [](const compiler::PlanNode& node,
                               runtime::RunContext& context) {
            const auto value = context.get_data(node.node_id, "value", "bytes.v1", "bytes");
            context.put_data(node.node_id, "result", "bytes.v1", "bytes", value);
        }));
    runtime::LanguageStateStore state;
    runtime::RunContext context("hybrid-composite", "language");
    runtime::BlueprintLanguageRuntime language(program, executors, nullptr, state);
    auto result = language.invoke("hybrid-composite", "root/hybrid",
                                  {{"input", {4, 5, 6}}}, context);
    REQUIRE(result.ok());
    REQUIRE(result.value().outputs.at("output") ==
            runtime::RunContext::DataPayload{4, 5, 6});
}

TEST_CASE("compiled callable seeds fixed Blueprint payloads inside its isolated frame",
          "[language][runtime][composite][payload]") {
    compiler::CompiledCallable callable;
    callable.asset_id = "fixed-payload-composite";
    callable.asset_digest = "fixed-payload-digest";
    callable.signature.kind = blueprint::CallableKind::kProcedure;
    callable.signature.signature_id = "fixed-payload-composite";

    compiler::PlanNode fixed;
    fixed.node_id = "fixed";
    fixed.manifest_node_id = "test.fixed.copy";
    fixed.inputs = {pin("input")};
    fixed.outputs = {pin("output")};
    compiler::PlanNode ret;
    ret.node_id = "return";
    ret.manifest_node_id = "Builtin.Language";
    ret.language.kind = blueprint::LanguageNodeKind::kReturn;
    ret.inputs = {pin("result")};
    callable.nodes = {fixed, ret};
    callable.edges = {edge("fixed-result", "fixed", "output", "return", "result")};
    callable.topological_order = {"fixed", "return"};
    callable.node_payloads.emplace("fixed", nlohmann::json{{"value", 13}});

    compiler::LanguageProgram program;
    program.root_asset_id = callable.asset_id;
    program.digest = "fixed-payload-program";
    const auto callable_asset_id = callable.asset_id;
    program.callables.push_back(std::move(callable));
    runtime::NodeExecutorRegistry executors;
    REQUIRE(executors.register_executor(
        "test.fixed.copy", [](const compiler::PlanNode& node,
                               runtime::RunContext& context) {
            context.put_data(
                node.node_id, "output", "bytes.v1", "bytes",
                context.get_data(node.node_id, "input", "bytes.v1", "bytes"));
        }));
    runtime::LanguageStateStore state;
    runtime::RunContext context("fixed-payload-run", "language");
    runtime::BlueprintLanguageRuntime language(program, executors, nullptr, state);

    const auto result = language.invoke(callable_asset_id, "root/fixed", {}, context);
    INFO((result.is_error() ? result.status().message() : std::string{}));
    REQUIRE(result.ok());
    const std::string payload(result.value().outputs.at("result").begin(),
                              result.value().outputs.at("result").end());
    CHECK(nlohmann::json::parse(payload) == nlohmann::json{{"value", 13}});
}

TEST_CASE("language state transaction rolls back when callable execution fails",
          "[language][runtime][state][defensive]") {
    auto callable = identity_callable("stateful");
    callable.signature.kind = blueprint::CallableKind::kProcedure;
    callable.state_cells.push_back({.id="counter",.schema_id="bytes.v1",.type_id="bytes",
                                    .default_value=nlohmann::json::array({0}),.max_bytes=64});
    compiler::PlanNode write;
    write.node_id="write";write.manifest_node_id="Builtin.Language";
    write.language.kind=blueprint::LanguageNodeKind::kStateWrite;write.language.state_id="counter";
    write.inputs.push_back(pin("value"));
    compiler::PlanNode fail;
    fail.node_id="fail";fail.manifest_node_id="test.fail";
    callable.nodes.insert(callable.nodes.begin()+1,write);
    callable.nodes.insert(callable.nodes.begin()+2,fail);
    callable.edges.push_back(edge("write-value","entry","value","write","value"));
    callable.topological_order={"entry","write","fail","return"};
    compiler::LanguageProgram program;program.root_asset_id="root";program.digest="program";
    program.callables.push_back(callable);
    runtime::NodeExecutorRegistry executors;
    REQUIRE(executors.register_executor("test.fail",[](const auto&,auto&){throw std::runtime_error("fail");}));
    runtime::LanguageStateStore state;
    runtime::RunContext context("language-fail","language");
    runtime::BlueprintLanguageRuntime language(program,executors,nullptr,state);
    CHECK_FALSE(language.invoke("stateful","root/call.stateful",{{"value",{9}}},context).ok());
    CHECK_FALSE(state.contains("root/call.stateful/counter"));
}

TEST_CASE("pure callable cache reuses identical typed inputs and invalidates changes",
          "[language][runtime][cache]") {
    auto callable = identity_callable("cached");
    compiler::PlanNode count;
    count.node_id="count";count.manifest_node_id="test.count";
    count.inputs.push_back(pin("value"));count.outputs.push_back(pin("result"));
    callable.nodes.insert(callable.nodes.begin()+1,count);
    callable.edges.clear();
    callable.edges.push_back(edge("to-count","entry","value","count","value"));
    callable.edges.push_back(edge("to-return","count","result","return","result"));
    callable.topological_order={"entry","count","return"};
    compiler::LanguageProgram program;program.root_asset_id="root";program.digest="program";
    program.callables.push_back(callable);
    std::size_t calls=0;
    runtime::NodeExecutorRegistry executors;
    REQUIRE(executors.register_executor("test.count",[&](const auto& node,auto& context){
        ++calls;
        const auto input=context.get_data(node.node_id,"value","bytes.v1","bytes");
        context.put_data(node.node_id,"result","bytes.v1","bytes",input);
    }));
    const auto root=std::filesystem::temp_directory_path()/"openocean-pbe05-language-cache";
    std::filesystem::remove_all(root);
    cache::FileCacheStore cache(root.string());
    runtime::RunContext context("cache-language","language");context.set_cache_store(&cache);
    runtime::LanguageStateStore state;
    runtime::BlueprintLanguageRuntime language(program,executors,nullptr,state);
    REQUIRE(language.invoke("cached","root/cached",{{"value",{1}}},context).ok());
    REQUIRE(language.invoke("cached","root/cached",{{"value",{1}}},context).ok());
    CHECK(calls==1);
    REQUIRE(language.invoke("cached","root/cached",{{"value",{2}}},context).ok());
    CHECK(calls==2);
}

TEST_CASE("state read materializes the declared default value",
          "[language][runtime][state]") {
    auto callable=identity_callable("state-default");
    callable.signature.kind=blueprint::CallableKind::kProcedure;
    callable.state_cells.push_back({.id="counter",.schema_id="json.v1",.type_id="json",
                                    .default_value=7,.max_bytes=64});
    compiler::PlanNode read;
    read.node_id="read";read.manifest_node_id="Builtin.Language";
    read.language.kind=blueprint::LanguageNodeKind::kStateRead;read.language.state_id="counter";
    read.outputs.push_back(pin("result"));
    callable.nodes.insert(callable.nodes.begin()+1,read);
    callable.edges={edge("to-return","read","result","return","result")};
    callable.topological_order={"entry","read","return"};
    compiler::LanguageProgram program;program.root_asset_id="root";program.digest="program";
    program.callables.push_back(callable);
    runtime::NodeExecutorRegistry executors;runtime::LanguageStateStore state;
    runtime::RunContext context("language-default","language");
    runtime::BlueprintLanguageRuntime language(program,executors,nullptr,state);
    const auto result=language.invoke("state-default","root/default",{},context);
    REQUIRE(result.ok());
    CHECK(result.value().outputs.at("result")==runtime::RunContext::DataPayload{'7'});
    CHECK_FALSE(state.contains("root/default/counter"));
}

TEST_CASE("state write enforces the declared cell byte budget before commit",
          "[language][runtime][state][defensive]") {
    auto callable=identity_callable("state-budget");
    callable.signature.kind=blueprint::CallableKind::kProcedure;
    callable.state_cells.push_back({.id="tiny",.schema_id="bytes.v1",.type_id="bytes",
                                    .default_value=nlohmann::json::array(),.max_bytes=1});
    compiler::PlanNode write;
    write.node_id="write";write.manifest_node_id="Builtin.Language";
    write.language.kind=blueprint::LanguageNodeKind::kStateWrite;write.language.state_id="tiny";
    write.inputs.push_back(pin("value"));
    callable.nodes.insert(callable.nodes.begin()+1,write);
    callable.edges.push_back(edge("write-value","entry","value","write","value"));
    callable.topological_order={"entry","write","return"};
    compiler::LanguageProgram program;program.root_asset_id="root";program.digest="program";
    program.callables.push_back(callable);
    runtime::NodeExecutorRegistry executors;runtime::LanguageStateStore state;
    runtime::RunContext context("language-budget","language");
    runtime::BlueprintLanguageRuntime language(program,executors,nullptr,state);
    const auto result=language.invoke("state-budget","root/budget",{{"value",{1,2}}},context);
    CHECK_FALSE(result.ok());
    CHECK_FALSE(state.contains("root/budget/tiny"));
}

TEST_CASE("language debugger exposes isolated call frame at an internal node",
          "[language][debug][call-stack]") {
    compiler::LanguageProgram program;program.root_asset_id="root";program.digest="program";
    program.callables.push_back(identity_callable("identity-debug"));
    runtime::NodeExecutorRegistry executors;runtime::LanguageStateStore state;
    runtime::RunContext context("language-debug","language");
    debug::DebugSessionConfig config;config.debug_session_id="debug-language";
    config.run_id=context.run_id();
    debug::DebugBreakpoint breakpoint;breakpoint.breakpoint_id="return";
    breakpoint.kind=debug::DebugBreakpointKind::kBeforeNode;breakpoint.node_id="return";
    config.breakpoints.push_back(breakpoint);
    auto controller=debug::DebugController::create(config);REQUIRE(controller.ok());
    REQUIRE(controller.value()->start().ok());context.set_debug_controller(controller.value());
    runtime::BlueprintLanguageRuntime language(program,executors,nullptr,state);
    std::optional<Result<runtime::LanguageInvocationResult>> result;
    std::jthread worker([&]{result=language.invoke("identity-debug","root/call",{{"value",{4}}},context);});
    for(int i=0;i<200&&controller.value()->status().state!=debug::DebugSessionState::kPaused;++i)
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    REQUIRE(controller.value()->status().state==debug::DebugSessionState::kPaused);
    const auto stack=controller.value()->call_stack();
    REQUIRE(stack.size()==1);
    CHECK(stack.front().asset_id=="identity-debug");
    CHECK(stack.front().current_node_id=="return");
    REQUIRE(controller.value()->continue_execution().ok());worker.join();
    REQUIRE(result.has_value());CHECK(result->ok());
}
