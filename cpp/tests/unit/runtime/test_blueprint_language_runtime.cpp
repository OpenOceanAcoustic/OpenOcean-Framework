#include "openocean/runtime/blueprint_language_runtime.hpp"
#include "openocean/runtime/execution_context.hpp"
#include "openocean/cache/cache_store.hpp"
#include "openocean/debug/debug_controller.hpp"

#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <chrono>
#include <thread>
#include <set>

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
    // This callable has no public input; its result comes from declared state.
    callable.signature.parameters.erase(callable.signature.parameters.begin());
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

namespace {
compiler::CompiledCallable calling_callable(std::string name, std::string target) {
    auto callable = identity_callable(std::move(name));
    callable.signature.kind = blueprint::CallableKind::kProcedure;
    compiler::PlanNode call;
    call.node_id="child"; call.manifest_node_id="Builtin.Language";
    call.language.kind=blueprint::LanguageNodeKind::kCall; call.language.target_asset_id=std::move(target);
    call.inputs={pin("value")}; call.outputs={pin("result")};
    callable.nodes.insert(callable.nodes.begin()+1, call);
    callable.edges={edge("in", "entry", "value", "child", "value"),
                    edge("out", "child", "result", "return", "result")};
    callable.topological_order={"entry", "child", "return"};
    return callable;
}

compiler::CompiledCallable stateful_callable(std::string name) {
    auto callable=identity_callable(std::move(name));
    callable.signature.kind=blueprint::CallableKind::kProcedure;
    callable.state_cells.push_back({.id="counter",.schema_id="bytes.v1",.type_id="bytes",
        .default_value=nlohmann::json::array({0}),.max_bytes=64});
    compiler::PlanNode write;
    write.node_id="write";write.manifest_node_id="Builtin.Language";
    write.language.kind=blueprint::LanguageNodeKind::kStateWrite;write.language.state_id="counter";
    write.inputs={pin("value")};
    callable.nodes.insert(callable.nodes.begin()+1,write);
    callable.edges.push_back(edge("write", "entry", "value", "write", "value"));
    callable.topological_order={"entry","write","return"};
    return callable;
}
}

TEST_CASE("language calls use bounded explicit continuations and reject forged recursion", "[language][runtime][frames][defensive]") {
    compiler::LanguageProgram program;
    program.digest="nested-program";
    for (unsigned index=0; index<63; ++index)
        program.callables.push_back(calling_callable("f"+std::to_string(index),"f"+std::to_string(index+1)));
    program.callables.push_back(identity_callable("f63"));
    runtime::NodeExecutorRegistry executors;
    runtime::LanguageStateStore state;
    runtime::RunContext context("deep", "language");
    runtime::BlueprintLanguageRuntime language(program,executors,nullptr,state);
    const auto result=language.invoke("f0","root",{{"value",{7,8}}},context);
    REQUIRE(result.ok());
    CHECK(result.value().outputs.at("result")==runtime::RunContext::DataPayload{7,8});
    program.callables.back()=calling_callable("f63","f0");
    runtime::RunContext invalid_context("recursion", "language");
    runtime::BlueprintLanguageRuntime invalid(program,executors,nullptr,state);
    const auto failed=invalid.invoke("f0","root",{{"value",{1}}},invalid_context);
    CHECK_FALSE(failed.ok());
    CHECK(invalid_context.checkpoint_data().empty());
    CHECK(failed.status().field_path().find("calls/root/child")!=std::string::npos);
}

TEST_CASE("failed nested call rolls back child state and only its owned payloads", "[language][runtime][frames][defensive]") {
    auto parent=calling_callable("parent","child");
    compiler::PlanNode fail;
    fail.node_id="fail";fail.manifest_node_id="test.fail.after.child";
    parent.nodes.insert(parent.nodes.end()-1,fail);
    parent.topological_order={"entry","child","fail","return"};
    compiler::LanguageProgram program;
    program.callables={parent,stateful_callable("child")};
    runtime::NodeExecutorRegistry executors;
    REQUIRE(executors.register_executor("test.fail.after.child",[](const auto&,auto& context){
        context.put_data("unrelated","result","bytes.v1","bytes",{42});
        throw std::runtime_error("parent failed after successful child");
    }));
    runtime::LanguageStateStore state;
    runtime::RunContext context("rollback", "language");
    runtime::BlueprintLanguageRuntime language(program,executors,nullptr,state);
    const auto result=language.invoke("parent","root",{{"value",{9}}},context);
    CHECK_FALSE(result.ok());
    CHECK(state.snapshot().empty());
    CHECK(context.checkpoint_data().size()==1);
    CHECK(context.get_data("unrelated","result","bytes.v1","bytes")==runtime::RunContext::DataPayload{42});
    CHECK(result.status().node_id()=="fail");
}

TEST_CASE("callable state is isolated by run and stable instance path", "[language][runtime][state]") {
    compiler::LanguageProgram program;
    program.callables={stateful_callable("state")};
    runtime::NodeExecutorRegistry executors;
    runtime::LanguageStateStore state;
    runtime::BlueprintLanguageRuntime language(program,executors,nullptr,state);
    runtime::RunContext first("first", "language"),second("second", "language");
    REQUIRE(language.invoke("state","root/one",{{"value",{1}}},first).ok());
    REQUIRE(language.invoke("state","root/two",{{"value",{2}}},first).ok());
    REQUIRE(language.invoke("state","root/one",{{"value",{3}}},second).ok());
    CHECK(state.snapshot().size()==3);
    REQUIRE(language.invoke("state","root/one",{{"value",{4}}},first).ok());
    CHECK(state.snapshot().size()==3);
    std::set<runtime::RunContext::DataPayload> values;
    for (const auto& [key,value]:state.snapshot()) { CHECK_FALSE(key.empty()); values.insert(value); }
    CHECK(values==std::set<runtime::RunContext::DataPayload>{{2},{3},{4}});
}

TEST_CASE("cancellation before commit never publishes callable output or state", "[language][runtime][cancel][defensive]") {
    auto callable=stateful_callable("cancel");
    compiler::PlanNode cancel;cancel.node_id="cancel";cancel.manifest_node_id="test.cancel";
    callable.nodes.insert(callable.nodes.end()-1,cancel);
    callable.topological_order={"entry","write","cancel","return"};
    compiler::LanguageProgram program;program.callables={callable};
    runtime::NodeExecutorRegistry executors;
    REQUIRE(executors.register_executor("test.cancel",[](const auto&,auto& context){context.request_cancel();}));
    runtime::LanguageStateStore state;
    runtime::RunContext context("cancel", "language");
    runtime::BlueprintLanguageRuntime language(program,executors,nullptr,state);
    const auto result=language.invoke("cancel","root",{{"value",{9}}},context);
    REQUIRE_FALSE(result.ok());
    CHECK(result.status().code()==ErrorCode::kCancelled);
    CHECK(state.snapshot().empty());
    CHECK(context.checkpoint_data().empty());
}

TEST_CASE("missing required callable inputs and results fail explicitly", "[language][runtime][defensive]") {
    compiler::LanguageProgram program;program.callables={identity_callable("identity")};
    runtime::NodeExecutorRegistry executors;
    runtime::LanguageStateStore state;
    runtime::RunContext context("missing", "language");
    runtime::BlueprintLanguageRuntime language(program,executors,nullptr,state);
    CHECK_FALSE(language.invoke("identity","root",{},context).ok());
    CHECK(context.checkpoint_data().empty());
    program.callables.front().nodes.back().inputs.clear();
    program.callables.front().edges.clear();
    const auto result=language.invoke("identity","root",{{"value",{1}}},context);
    CHECK_FALSE(result.ok());
    CHECK(result.status().code()==ErrorCode::kFieldMissing);
    CHECK(context.checkpoint_data().empty());
}

TEST_CASE("deepest breakpoint retains parent continuations through cooperative resume", "[language][runtime][debug][frames]") {
    compiler::LanguageProgram program;
    program.callables={calling_callable("parent","middle"),calling_callable("middle","leaf"),identity_callable("leaf")};
    runtime::NodeExecutorRegistry executors;
    runtime::LanguageStateStore state;
    runtime::RunContext context("nested-debug","language");
    debug::DebugSessionConfig config;config.debug_session_id="nested-session";config.run_id=context.run_id();
    debug::DebugBreakpoint breakpoint;
    breakpoint.breakpoint_id="leaf-return";breakpoint.kind=debug::DebugBreakpointKind::kBeforeNode;
    breakpoint.asset_id="leaf";breakpoint.node_id="return";
    config.breakpoints.push_back(breakpoint);
    auto controller=debug::DebugController::create(config);
    REQUIRE(controller.ok());REQUIRE(controller.value()->start().ok());context.set_debug_controller(controller.value());
    runtime::BlueprintLanguageRuntime language(program,executors,nullptr,state);
    std::optional<Result<runtime::LanguageInvocationResult>> result;
    std::jthread worker([&]{result=language.invoke("parent","root",{{"value",{6}}},context);});
    for(int i=0;i<1000&&controller.value()->status().state!=debug::DebugSessionState::kPaused;++i)
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    const auto stack=controller.value()->call_stack();
    CHECK(controller.value()->status().state==debug::DebugSessionState::kPaused);
    CHECK(stack.size()==3);
    if(stack.size()==3) {
        CHECK(stack.back().asset_id=="leaf");
        CHECK(stack.back().call_site_path=="root/child/child");
        CHECK(stack.front().current_node_id=="child");
    }
    REQUIRE(controller.value()->continue_execution().ok());
    worker.join();
    REQUIRE(result.has_value());REQUIRE(result->ok());
    CHECK(result->value().outputs.at("result")==runtime::RunContext::DataPayload{6});
    CHECK(controller.value()->call_stack().empty());
}

namespace {
compiler::CompiledCallable hybrid_calling_callable(std::string name,std::string target) {
    auto callable=calling_callable(std::move(name),std::move(target));
    callable.execution_model=blueprint::GraphExecutionModel::kHybridToken;
    auto exec=[](std::string id){auto value=pin(std::move(id));value.kind=blueprint::PinKind::kExec;
        value.type_id.clear();value.schema_id.clear();return value;};
    callable.nodes.front().language.kind=blueprint::LanguageNodeKind::kNone;
    callable.nodes.front().control.kind=blueprint::ControlNodeKind::kEntry;
    callable.nodes.front().outputs.push_back(exec("out"));
    callable.nodes[1].inputs.push_back(exec("in"));
    callable.nodes[1].outputs.push_back(exec("out"));
    callable.nodes.back().language.kind=blueprint::LanguageNodeKind::kNone;
    callable.nodes.back().control.kind=blueprint::ControlNodeKind::kReturn;
    callable.nodes.back().inputs.push_back(exec("in"));
    callable.control_flow.entry_node_id="entry";
    callable.control_flow.successors={
        {.edge_id="entry-call",.source_node_id="entry",.source_pin_id="out",.target_node_id="child",.target_pin_id="in"},
        {.edge_id="call-return",.source_node_id="child",.source_pin_id="out",.target_node_id="return",.target_pin_id="in"}};
    callable.public_bindings={
        {.public_pin_id="value",.direction=blueprint::PinDirection::kInput,.kind=blueprint::PinKind::kData,
         .schema_id="bytes.v1",.type_id="bytes",.internal_node_id="entry",.internal_pin_id="value",.field_path=""},
        {.public_pin_id="result",.direction=blueprint::PinDirection::kOutput,.kind=blueprint::PinKind::kData,
         .schema_id="bytes.v1",.type_id="bytes",.internal_node_id="return",.internal_pin_id="result",.field_path=""}};
    return callable;
}
}

TEST_CASE("hybrid reentry shares parent transaction and stable child instance state", "[language][runtime][hybrid][state][defensive]") {
    auto parent=calling_callable("parent","middle");
    compiler::PlanNode fail;fail.node_id="fail";fail.manifest_node_id="test.fail";
    parent.nodes.insert(parent.nodes.end()-1,fail);
    parent.topological_order={"entry","child","fail","return"};
    compiler::LanguageProgram program;
    program.callables={parent,hybrid_calling_callable("middle","leaf"),stateful_callable("leaf")};
    runtime::NodeExecutorRegistry executors;
    REQUIRE(executors.register_executor("test.fail",[](const auto&,auto&){throw std::runtime_error("fail");}));
    runtime::LanguageStateStore state;
    runtime::BlueprintLanguageRuntime language(program,executors,nullptr,state);
    runtime::RunContext failed_context("hybrid-rollback","language");
    const auto failed=language.invoke("parent","root",{{"value",{9}}},failed_context);
    CHECK_FALSE(failed.ok());
    CHECK(state.snapshot().empty());
    CHECK(failed_context.checkpoint_data().empty());
    runtime::RunContext context("hybrid-instance","language");
    auto result=language.invoke("middle","root",{{"value",{1}}},context);
    if (!result.ok()) INFO(result.status().message());
    REQUIRE(result.ok());
    REQUIRE(state.snapshot().size()==1);
    result=language.invoke("middle","root",{{"value",{2}}},context);
    REQUIRE(result.ok());
    REQUIRE(state.snapshot().size()==1);
    CHECK(state.snapshot().begin()->second==runtime::RunContext::DataPayload{2});
}

TEST_CASE("rollback data erasure matches exact node identities", "[language][runtime][frames][defensive]") {
    runtime::RunContext context("erase","language");
    context.put_data("frame::node","value","bytes.v1","bytes",{1});
    context.put_data("frame::node.other","value","bytes.v1","bytes",{2});
    const auto branch=runtime::ContextAddress::root().child(runtime::ContextSegmentKind::kBranch,"then");
    REQUIRE(branch.ok());
    context.put_data(branch.value(),"frame::node","value","bytes.v1","bytes",{3});
    context.erase_node_data({"frame::node"});
    CHECK(context.checkpoint_data().size()==1);
    CHECK(context.get_data("frame::node.other","value","bytes.v1","bytes")==runtime::RunContext::DataPayload{2});
}

TEST_CASE("repeated nested callable assets have separate mutable instances", "[language][runtime][frames][state]") {
    auto parent=calling_callable("parent","leaf");
    auto second=parent.nodes[1];second.node_id="second";
    parent.nodes.insert(parent.nodes.end()-1,second);
    parent.topological_order={"entry","child","second","return"};
    parent.edges.push_back(edge("second-input","entry","value","second","value"));
    compiler::LanguageProgram program;program.callables={parent,stateful_callable("leaf")};
    runtime::NodeExecutorRegistry executors;runtime::LanguageStateStore state;
    runtime::RunContext context("instances","language");
    runtime::BlueprintLanguageRuntime language(program,executors,nullptr,state);
    REQUIRE(language.invoke("parent","root",{{"value",{1}}},context).ok());
    REQUIRE(state.snapshot().size()==2);
    REQUIRE(language.invoke("parent","root",{{"value",{2}}},context).ok());
    REQUIRE(state.snapshot().size()==2);
    for(const auto& [key,value]:state.snapshot()) {CHECK_FALSE(key.empty());CHECK(value==runtime::RunContext::DataPayload{2});}
}
