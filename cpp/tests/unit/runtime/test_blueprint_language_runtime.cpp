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
