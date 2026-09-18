#include <catch2/catch_test_macros.hpp>
#include <chrono>
#include <condition_variable>
#include <filesystem>
#include <mutex>
#include <set>
#include <thread>

#include "openocean/api/runner.hpp"
#include "openocean/cache/cache_store.hpp"
#include "openocean/debug/debug_controller.hpp"
#include "openocean/nodes/builtin_nodes.hpp"
#include "openocean/runtime/blueprint_language_runtime.hpp"
#include "openocean/runtime/execution_context.hpp"
#include "openocean/runtime/hybrid_token_executor.hpp"

namespace {
using namespace openocean;

std::string runtime_node(const runtime::RunContext& context, std::string_view path,
                         std::string_view source, std::uint64_t invocation = 0) {
    for (const auto& [id, attrs] : context.all_node_provenance_attributes()) {
        if (attrs.contains("language.call_site_path") &&
            attrs.contains("language.source_node_id") &&
            attrs.at("language.call_site_path") == path &&
            attrs.at("language.source_node_id") == source &&
            attrs.at("language.invocation") == std::to_string(invocation))
            return id;
    }
    return {};
}

compiler::PlanPinContract pin(std::string id) {
    compiler::PlanPinContract value;
    value.pin_id = std::move(id);
    value.schema_id = "bytes.v1";
    value.type_id = "bytes";
    return value;
}

compiler::PlanEdge edge(std::string id, std::string from, std::string from_pin, std::string to,
                        std::string to_pin) {
    compiler::PlanEdge value;
    value.edge_id = std::move(id);
    value.from_node_id = std::move(from);
    value.from_pin_id = std::move(from_pin);
    value.to_node_id = std::move(to);
    value.to_pin_id = std::move(to_pin);
    value.kind = blueprint::EdgeKind::kData;
    value.schema_id = "bytes.v1";
    value.from_type_id = "bytes";
    value.to_type_id = "bytes";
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
    callable.signature.parameters = {{.id = "value",
                                      .direction = blueprint::FunctionParameterDirection::kInput,
                                      .schema_id = "bytes.v1",
                                      .type_id = "bytes",
                                      .required = true,
                                      .default_value = std::nullopt},
                                     {.id = "result",
                                      .direction = blueprint::FunctionParameterDirection::kOutput,
                                      .schema_id = "bytes.v1",
                                      .type_id = "bytes",
                                      .required = true,
                                      .default_value = std::nullopt}};
    compiler::PlanNode entry;
    entry.node_id = "entry";
    entry.manifest_node_id = "Builtin.Language";
    entry.language.kind = blueprint::LanguageNodeKind::kEntry;
    entry.outputs.push_back(pin("value"));
    compiler::PlanNode ret;
    ret.node_id = "return";
    ret.manifest_node_id = "Builtin.Language";
    ret.language.kind = blueprint::LanguageNodeKind::kReturn;
    ret.inputs.push_back(pin("result"));
    callable.nodes = {entry, ret};
    callable.edges = {edge("pass", "entry", "value", "return", "result")};
    callable.topological_order = {"entry", "return"};
    return callable;
}
}  // namespace

TEST_CASE("language runtime publishes typed return values from an isolated frame",
          "[language][runtime][unit]") {
    compiler::LanguageProgram program;
    program.root_asset_id = "root";
    program.digest = "program";
    program.callables.push_back(identity_callable("identity"));
    runtime::NodeExecutorRegistry executors;
    runtime::LanguageStateStore state;
    runtime::RunContext context("language-run", "language");
    runtime::BlueprintLanguageRuntime language(program, executors, nullptr, state);
    const auto result =
        language.invoke("identity", "root/call.identity", {{"value", {1, 2, 3}}}, context);
    REQUIRE(result.ok());
    CHECK(result.value().outputs.at("result") == runtime::RunContext::DataPayload{1, 2, 3});
    CHECK_FALSE(result.value().frame_id.empty());
    CHECK(context.node_provenance_attributes(runtime_node(context, "root/call.identity", "entry"))
              .at("language.frame_id") == result.value().frame_id);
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
    const auto result = language.invoke("composite-identity", "root/composite",
                                        {{"external_input", {7, 8, 9}}}, context);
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
        {.edge_id = "entry-action",
         .source_node_id = "entry",
         .source_pin_id = "out",
         .target_node_id = "action",
         .target_pin_id = "in"},
        {.edge_id = "action-return",
         .source_node_id = "action",
         .source_pin_id = "out",
         .target_node_id = "return",
         .target_pin_id = "in"},
    };
    callable.public_bindings = {
        {.public_pin_id = "input",
         .direction = blueprint::PinDirection::kInput,
         .kind = blueprint::PinKind::kData,
         .schema_id = "bytes.v1",
         .type_id = "bytes",
         .internal_node_id = "entry",
         .internal_pin_id = "value",
         .field_path = ""},
        {.public_pin_id = "output",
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
    program.digest = "hybrid-program";
    program.callables.push_back(std::move(callable));
    runtime::NodeExecutorRegistry executors;
    REQUIRE(executors.register_executor(
        "test.hybrid.copy", [](const compiler::PlanNode& node, runtime::RunContext& context) {
            const auto value = context.get_data(node.node_id, "value", "bytes.v1", "bytes");
            context.put_data(node.node_id, "result", "bytes.v1", "bytes", value);
        }));
    runtime::LanguageStateStore state;
    runtime::RunContext context("hybrid-composite", "language");
    runtime::BlueprintLanguageRuntime language(program, executors, nullptr, state);
    auto result =
        language.invoke("hybrid-composite", "root/hybrid", {{"input", {4, 5, 6}}}, context);
    REQUIRE(result.ok());
    REQUIRE(result.value().outputs.at("output") == runtime::RunContext::DataPayload{4, 5, 6});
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
        "test.fixed.copy", [](const compiler::PlanNode& node, runtime::RunContext& context) {
            context.put_data(node.node_id, "output", "bytes.v1", "bytes",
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
    callable.state_cells.push_back({.id = "counter",
                                    .schema_id = "bytes.v1",
                                    .type_id = "bytes",
                                    .default_value = nlohmann::json::array({0}),
                                    .max_bytes = 64});
    compiler::PlanNode write;
    write.node_id = "write";
    write.manifest_node_id = "Builtin.Language";
    write.language.kind = blueprint::LanguageNodeKind::kStateWrite;
    write.language.state_id = "counter";
    write.inputs.push_back(pin("value"));
    compiler::PlanNode fail;
    fail.node_id = "fail";
    fail.manifest_node_id = "test.fail";
    callable.nodes.insert(callable.nodes.begin() + 1, write);
    callable.nodes.insert(callable.nodes.begin() + 2, fail);
    callable.edges.push_back(edge("write-value", "entry", "value", "write", "value"));
    callable.topological_order = {"entry", "write", "fail", "return"};
    compiler::LanguageProgram program;
    program.root_asset_id = "root";
    program.digest = "program";
    program.callables.push_back(callable);
    runtime::NodeExecutorRegistry executors;
    REQUIRE(executors.register_executor(
        "test.fail", [](const auto&, auto&) { throw std::runtime_error("fail"); }));
    runtime::LanguageStateStore state;
    runtime::RunContext context("language-fail", "language");
    runtime::BlueprintLanguageRuntime language(program, executors, nullptr, state);
    CHECK_FALSE(language.invoke("stateful", "root/call.stateful", {{"value", {9}}}, context).ok());
    CHECK(state.snapshot().empty());
}

TEST_CASE("pure callable cache reuses identical typed inputs and invalidates changes",
          "[language][runtime][cache]") {
    auto callable = identity_callable("cached");
    compiler::PlanNode count;
    count.node_id = "count";
    count.manifest_node_id = "test.count";
    count.inputs.push_back(pin("value"));
    count.outputs.push_back(pin("result"));
    callable.nodes.insert(callable.nodes.begin() + 1, count);
    callable.edges.clear();
    callable.edges.push_back(edge("to-count", "entry", "value", "count", "value"));
    callable.edges.push_back(edge("to-return", "count", "result", "return", "result"));
    callable.topological_order = {"entry", "count", "return"};
    compiler::LanguageProgram program;
    program.root_asset_id = "root";
    program.digest = "program";
    program.callables.push_back(callable);
    std::size_t calls = 0;
    runtime::NodeExecutorRegistry executors;
    REQUIRE(executors.register_executor("test.count", [&](const auto& node, auto& context) {
        ++calls;
        const auto input = context.get_data(node.node_id, "value", "bytes.v1", "bytes");
        context.put_data(node.node_id, "result", "bytes.v1", "bytes", input);
    }));
    const auto root = std::filesystem::temp_directory_path() / "openocean-pbe05-language-cache";
    std::filesystem::remove_all(root);
    cache::FileCacheStore cache(root.string());
    runtime::RunContext context("cache-language", "language");
    context.set_cache_store(&cache);
    runtime::LanguageStateStore state;
    runtime::BlueprintLanguageRuntime language(program, executors, nullptr, state);
    REQUIRE(language.invoke("cached", "root/cached", {{"value", {1}}}, context).ok());
    REQUIRE(language.invoke("cached", "root/cached", {{"value", {1}}}, context).ok());
    CHECK(calls == 1);
    REQUIRE(language.invoke("cached", "root/cached", {{"value", {2}}}, context).ok());
    CHECK(calls == 2);
}

TEST_CASE("state read materializes the declared default value", "[language][runtime][state]") {
    auto callable = identity_callable("state-default");
    callable.signature.kind = blueprint::CallableKind::kProcedure;
    // This callable has no public input; its result comes from declared state.
    callable.signature.parameters.erase(callable.signature.parameters.begin());
    callable.state_cells.push_back({.id = "counter",
                                    .schema_id = "json.v1",
                                    .type_id = "json",
                                    .default_value = 7,
                                    .max_bytes = 64});
    compiler::PlanNode read;
    read.node_id = "read";
    read.manifest_node_id = "Builtin.Language";
    read.language.kind = blueprint::LanguageNodeKind::kStateRead;
    read.language.state_id = "counter";
    read.outputs.push_back(pin("result"));
    callable.nodes.insert(callable.nodes.begin() + 1, read);
    callable.edges = {edge("to-return", "read", "result", "return", "result")};
    callable.topological_order = {"entry", "read", "return"};
    compiler::LanguageProgram program;
    program.root_asset_id = "root";
    program.digest = "program";
    program.callables.push_back(callable);
    runtime::NodeExecutorRegistry executors;
    runtime::LanguageStateStore state;
    runtime::RunContext context("language-default", "language");
    runtime::BlueprintLanguageRuntime language(program, executors, nullptr, state);
    const auto result = language.invoke("state-default", "root/default", {}, context);
    REQUIRE(result.ok());
    CHECK(result.value().outputs.at("result") == runtime::RunContext::DataPayload{'7'});
    CHECK(state.snapshot().empty());
}

TEST_CASE("state write enforces the declared cell byte budget before commit",
          "[language][runtime][state][defensive]") {
    auto callable = identity_callable("state-budget");
    callable.signature.kind = blueprint::CallableKind::kProcedure;
    callable.state_cells.push_back({.id = "tiny",
                                    .schema_id = "bytes.v1",
                                    .type_id = "bytes",
                                    .default_value = nlohmann::json::array(),
                                    .max_bytes = 1});
    compiler::PlanNode write;
    write.node_id = "write";
    write.manifest_node_id = "Builtin.Language";
    write.language.kind = blueprint::LanguageNodeKind::kStateWrite;
    write.language.state_id = "tiny";
    write.inputs.push_back(pin("value"));
    callable.nodes.insert(callable.nodes.begin() + 1, write);
    callable.edges.push_back(edge("write-value", "entry", "value", "write", "value"));
    callable.topological_order = {"entry", "write", "return"};
    compiler::LanguageProgram program;
    program.root_asset_id = "root";
    program.digest = "program";
    program.callables.push_back(callable);
    runtime::NodeExecutorRegistry executors;
    runtime::LanguageStateStore state;
    runtime::RunContext context("language-budget", "language");
    runtime::BlueprintLanguageRuntime language(program, executors, nullptr, state);
    const auto result =
        language.invoke("state-budget", "root/budget", {{"value", {1, 2}}}, context);
    CHECK_FALSE(result.ok());
    CHECK(state.snapshot().empty());
}

TEST_CASE("language debugger exposes isolated call frame at an internal node",
          "[language][debug][call-stack]") {
    compiler::LanguageProgram program;
    program.root_asset_id = "root";
    program.digest = "program";
    program.callables.push_back(identity_callable("identity-debug"));
    runtime::NodeExecutorRegistry executors;
    runtime::LanguageStateStore state;
    runtime::RunContext context("language-debug", "language");
    debug::DebugSessionConfig config;
    config.debug_session_id = "debug-language";
    config.run_id = context.run_id();
    debug::DebugBreakpoint breakpoint;
    breakpoint.breakpoint_id = "return";
    breakpoint.kind = debug::DebugBreakpointKind::kBeforeNode;
    breakpoint.node_id = "return";
    config.breakpoints.push_back(breakpoint);
    auto controller = debug::DebugController::create(config);
    REQUIRE(controller.ok());
    REQUIRE(controller.value()->start().ok());
    context.set_debug_controller(controller.value());
    runtime::BlueprintLanguageRuntime language(program, executors, nullptr, state);
    std::optional<Result<runtime::LanguageInvocationResult>> result;
    std::jthread worker([&] {
        result = language.invoke("identity-debug", "root/call", {{"value", {4}}}, context);
    });
    for (int i = 0;
         i < 200 && controller.value()->status().state != debug::DebugSessionState::kPaused; ++i)
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    REQUIRE(controller.value()->status().state == debug::DebugSessionState::kPaused);
    const auto stack = controller.value()->call_stack();
    REQUIRE(stack.size() == 1);
    CHECK(stack.front().asset_id == "identity-debug");
    CHECK(stack.front().current_node_id == "return");
    REQUIRE(controller.value()->continue_execution().ok());
    worker.join();
    REQUIRE(result.has_value());
    CHECK(result->ok());
}

namespace {
compiler::CompiledCallable calling_callable(std::string name, std::string target) {
    auto callable = identity_callable(std::move(name));
    callable.signature.kind = blueprint::CallableKind::kProcedure;
    compiler::PlanNode call;
    call.node_id = "child";
    call.manifest_node_id = "Builtin.Language";
    call.language.kind = blueprint::LanguageNodeKind::kCall;
    call.language.target_asset_id = std::move(target);
    call.inputs = {pin("value")};
    call.outputs = {pin("result")};
    callable.nodes.insert(callable.nodes.begin() + 1, call);
    callable.edges = {edge("in", "entry", "value", "child", "value"),
                      edge("out", "child", "result", "return", "result")};
    callable.topological_order = {"entry", "child", "return"};
    return callable;
}

compiler::CompiledCallable stateful_callable(std::string name) {
    auto callable = identity_callable(std::move(name));
    callable.signature.kind = blueprint::CallableKind::kProcedure;
    callable.state_cells.push_back({.id = "counter",
                                    .schema_id = "bytes.v1",
                                    .type_id = "bytes",
                                    .default_value = nlohmann::json::array({0}),
                                    .max_bytes = 64});
    compiler::PlanNode write;
    write.node_id = "write";
    write.manifest_node_id = "Builtin.Language";
    write.language.kind = blueprint::LanguageNodeKind::kStateWrite;
    write.language.state_id = "counter";
    write.inputs = {pin("value")};
    callable.nodes.insert(callable.nodes.begin() + 1, write);
    callable.edges.push_back(edge("write", "entry", "value", "write", "value"));
    callable.topological_order = {"entry", "write", "return"};
    return callable;
}
}  // namespace

TEST_CASE("language calls use bounded explicit continuations and reject forged recursion",
          "[language][runtime][frames][defensive]") {
    compiler::LanguageProgram program;
    program.digest = "nested-program";
    for (unsigned index = 0; index < 63; ++index)
        program.callables.push_back(
            calling_callable("f" + std::to_string(index), "f" + std::to_string(index + 1)));
    program.callables.push_back(identity_callable("f63"));
    runtime::NodeExecutorRegistry executors;
    runtime::LanguageStateStore state;
    runtime::RunContext context("deep", "language");
    runtime::BlueprintLanguageRuntime language(program, executors, nullptr, state);
    const auto result = language.invoke("f0", "root", {{"value", {7, 8}}}, context);
    INFO((result.ok() ? std::string{} : result.status().message()));
    REQUIRE(result.ok());
    CHECK(result.value().outputs.at("result") == runtime::RunContext::DataPayload{7, 8});
    auto too_deep = program;
    too_deep.callables.back() = calling_callable("f63", "f64");
    too_deep.callables.push_back(identity_callable("f64"));
    runtime::RunContext depth_context("over-depth", "language");
    runtime::BlueprintLanguageRuntime bounded(too_deep, executors, nullptr, state);
    const auto depth_error = bounded.invoke("f0", "root", {{"value", {1}}}, depth_context);
    REQUIRE_FALSE(depth_error.ok());
    CHECK(depth_error.status().message().find("depth") != std::string::npos);
    CHECK(depth_context.checkpoint_data().empty());
    program.callables.back() = calling_callable("f63", "f0");
    runtime::RunContext invalid_context("recursion", "language");
    runtime::BlueprintLanguageRuntime invalid(program, executors, nullptr, state);
    const auto failed = invalid.invoke("f0", "root", {{"value", {1}}}, invalid_context);
    CHECK_FALSE(failed.ok());
    CHECK(invalid_context.checkpoint_data().empty());
    CHECK(failed.status().field_path().find("calls/root/child") != std::string::npos);
}

TEST_CASE("failed nested call rolls back child state and only its owned payloads",
          "[language][runtime][frames][defensive]") {
    auto parent = calling_callable("parent", "child");
    compiler::PlanNode fail;
    fail.node_id = "fail";
    fail.manifest_node_id = "test.fail.after.child";
    parent.nodes.insert(parent.nodes.end() - 1, fail);
    parent.topological_order = {"entry", "child", "fail", "return"};
    compiler::LanguageProgram program;
    program.callables = {parent, stateful_callable("child")};
    runtime::NodeExecutorRegistry executors;
    REQUIRE(executors.register_executor("test.fail.after.child", [](const auto&, auto& context) {
        context.put_data("unrelated", "result", "bytes.v1", "bytes", {42});
        throw std::runtime_error("parent failed after successful child");
    }));
    runtime::LanguageStateStore state;
    runtime::RunContext context("rollback", "language");
    runtime::BlueprintLanguageRuntime language(program, executors, nullptr, state);
    const auto result = language.invoke("parent", "root", {{"value", {9}}}, context);
    CHECK_FALSE(result.ok());
    CHECK(state.snapshot().empty());
    CHECK(context.checkpoint_data().size() == 1);
    CHECK(context.get_data("unrelated", "result", "bytes.v1", "bytes") ==
          runtime::RunContext::DataPayload{42});
    CHECK(result.status().node_id() == "fail");
}

TEST_CASE("callable state is isolated by run and stable instance path",
          "[language][runtime][state]") {
    compiler::LanguageProgram program;
    program.callables = {stateful_callable("state")};
    runtime::NodeExecutorRegistry executors;
    runtime::LanguageStateStore state;
    runtime::BlueprintLanguageRuntime language(program, executors, nullptr, state);
    runtime::RunContext first("first", "language"), second("second", "language");
    REQUIRE(language.invoke("state", "root/one", {{"value", {1}}}, first).ok());
    REQUIRE(language.invoke("state", "root/two", {{"value", {2}}}, first).ok());
    REQUIRE(language.invoke("state", "root/one", {{"value", {3}}}, second).ok());
    CHECK(state.snapshot().size() == 3);
    REQUIRE(language.invoke("state", "root/one", {{"value", {4}}}, first).ok());
    CHECK(state.snapshot().size() == 3);
    std::set<runtime::RunContext::DataPayload> values;
    for (const auto& [key, value] : state.snapshot()) {
        CHECK_FALSE(key.run_id.empty());
        CHECK_FALSE(key.state_id.empty());
        values.insert(value);
    }
    CHECK(values == std::set<runtime::RunContext::DataPayload>{{2}, {3}, {4}});
}

TEST_CASE("cancellation before commit never publishes callable output or state",
          "[language][runtime][cancel][defensive]") {
    auto callable = stateful_callable("cancel");
    compiler::PlanNode cancel;
    cancel.node_id = "cancel";
    cancel.manifest_node_id = "test.cancel";
    callable.nodes.insert(callable.nodes.end() - 1, cancel);
    callable.topological_order = {"entry", "write", "cancel", "return"};
    compiler::LanguageProgram program;
    program.callables = {callable};
    runtime::NodeExecutorRegistry executors;
    bool worker_throws = false;
    SECTION("cooperative cancellation") {}
    SECTION("worker reports cancellation through an exception") { worker_throws = true; }
    REQUIRE(executors.register_executor("test.cancel", [worker_throws](const auto&, auto& context) {
        context.request_cancel();
        if (worker_throws) throw std::runtime_error("worker request cancelled");
    }));
    runtime::LanguageStateStore state;
    runtime::RunContext context("cancel", "language");
    runtime::BlueprintLanguageRuntime language(program, executors, nullptr, state);
    const auto result = language.invoke("cancel", "root", {{"value", {9}}}, context);
    REQUIRE_FALSE(result.ok());
    CHECK(result.status().code() == ErrorCode::kCancelled);
    CHECK(state.snapshot().empty());
    CHECK(context.checkpoint_data().empty());
}

TEST_CASE("missing required callable inputs and results fail explicitly",
          "[language][runtime][defensive]") {
    compiler::LanguageProgram program;
    program.callables = {identity_callable("identity")};
    runtime::NodeExecutorRegistry executors;
    runtime::LanguageStateStore state;
    runtime::RunContext context("missing", "language");
    runtime::BlueprintLanguageRuntime language(program, executors, nullptr, state);
    CHECK_FALSE(language.invoke("identity", "root", {}, context).ok());
    CHECK(context.checkpoint_data().empty());
    program.callables.front().nodes.back().inputs.clear();
    program.callables.front().edges.clear();
    const auto result = language.invoke("identity", "root", {{"value", {1}}}, context);
    CHECK_FALSE(result.ok());
    CHECK(result.status().code() == ErrorCode::kFieldMissing);
    CHECK(context.checkpoint_data().empty());
}

TEST_CASE("deepest breakpoint retains parent continuations through cooperative resume",
          "[language][runtime][debug][frames]") {
    compiler::LanguageProgram program;
    program.callables = {calling_callable("parent", "middle"), calling_callable("middle", "leaf"),
                         identity_callable("leaf")};
    runtime::NodeExecutorRegistry executors;
    runtime::LanguageStateStore state;
    runtime::RunContext context("nested-debug", "language");
    debug::DebugSessionConfig config;
    config.debug_session_id = "nested-session";
    config.run_id = context.run_id();
    debug::DebugBreakpoint breakpoint;
    breakpoint.breakpoint_id = "leaf-return";
    breakpoint.kind = debug::DebugBreakpointKind::kBeforeNode;
    breakpoint.asset_id = "leaf";
    breakpoint.node_id = "return";
    config.breakpoints.push_back(breakpoint);
    auto controller = debug::DebugController::create(config);
    REQUIRE(controller.ok());
    REQUIRE(controller.value()->start().ok());
    context.set_debug_controller(controller.value());
    runtime::BlueprintLanguageRuntime language(program, executors, nullptr, state);
    std::optional<Result<runtime::LanguageInvocationResult>> result;
    std::jthread worker(
        [&] { result = language.invoke("parent", "root", {{"value", {6}}}, context); });
    for (int i = 0;
         i < 1000 && controller.value()->status().state != debug::DebugSessionState::kPaused; ++i)
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    const auto stack = controller.value()->call_stack();
    CHECK(controller.value()->status().state == debug::DebugSessionState::kPaused);
    CHECK(stack.size() == 3);
    if (stack.size() == 3) {
        CHECK(stack.back().asset_id == "leaf");
        CHECK(stack.back().call_site_path == "root/child/child");
        CHECK(stack.front().current_node_id == "child");
    }
    REQUIRE(controller.value()->continue_execution().ok());
    worker.join();
    REQUIRE(result.has_value());
    REQUIRE(result->ok());
    CHECK(result->value().outputs.at("result") == runtime::RunContext::DataPayload{6});
    CHECK(controller.value()->call_stack().empty());
}

namespace {
compiler::CompiledCallable hybrid_calling_callable(std::string name, std::string target) {
    auto callable = calling_callable(std::move(name), std::move(target));
    callable.execution_model = blueprint::GraphExecutionModel::kHybridToken;
    auto exec = [](std::string id) {
        auto value = pin(std::move(id));
        value.kind = blueprint::PinKind::kExec;
        value.type_id.clear();
        value.schema_id.clear();
        return value;
    };
    callable.nodes.front().language.kind = blueprint::LanguageNodeKind::kNone;
    callable.nodes.front().control.kind = blueprint::ControlNodeKind::kEntry;
    callable.nodes.front().outputs.push_back(exec("out"));
    callable.nodes[1].inputs.push_back(exec("in"));
    callable.nodes[1].outputs.push_back(exec("out"));
    callable.nodes.back().language.kind = blueprint::LanguageNodeKind::kNone;
    callable.nodes.back().control.kind = blueprint::ControlNodeKind::kReturn;
    callable.nodes.back().inputs.push_back(exec("in"));
    callable.control_flow.entry_node_id = "entry";
    callable.control_flow.successors = {{.edge_id = "entry-call",
                                         .source_node_id = "entry",
                                         .source_pin_id = "out",
                                         .target_node_id = "child",
                                         .target_pin_id = "in"},
                                        {.edge_id = "call-return",
                                         .source_node_id = "child",
                                         .source_pin_id = "out",
                                         .target_node_id = "return",
                                         .target_pin_id = "in"}};
    callable.public_bindings = {{.public_pin_id = "value",
                                 .direction = blueprint::PinDirection::kInput,
                                 .kind = blueprint::PinKind::kData,
                                 .schema_id = "bytes.v1",
                                 .type_id = "bytes",
                                 .internal_node_id = "entry",
                                 .internal_pin_id = "value",
                                 .field_path = ""},
                                {.public_pin_id = "result",
                                 .direction = blueprint::PinDirection::kOutput,
                                 .kind = blueprint::PinKind::kData,
                                 .schema_id = "bytes.v1",
                                 .type_id = "bytes",
                                 .internal_node_id = "return",
                                 .internal_pin_id = "result",
                                 .field_path = ""}};
    for (auto& node : callable.nodes) {
        node.plugin_id = "test.language";
        node.plugin_version = "1.0.0";
    }
    return callable;
}
}  // namespace

TEST_CASE("hybrid reentry shares parent transaction and stable child instance state",
          "[language][runtime][hybrid][state][defensive]") {
    auto parent = calling_callable("parent", "middle");
    compiler::PlanNode fail;
    fail.node_id = "fail";
    fail.manifest_node_id = "test.fail";
    parent.nodes.insert(parent.nodes.end() - 1, fail);
    parent.topological_order = {"entry", "child", "fail", "return"};
    compiler::LanguageProgram program;
    program.callables = {parent, hybrid_calling_callable("middle", "leaf"),
                         stateful_callable("leaf")};
    runtime::NodeExecutorRegistry executors;
    REQUIRE(executors.register_executor(
        "test.fail", [](const auto&, auto&) { throw std::runtime_error("fail"); }));
    runtime::LanguageStateStore state;
    runtime::BlueprintLanguageRuntime language(program, executors, nullptr, state);
    runtime::RunContext failed_context("hybrid-rollback", "language");
    const auto failed = language.invoke("parent", "root", {{"value", {9}}}, failed_context);
    CHECK_FALSE(failed.ok());
    CHECK(state.snapshot().empty());
    CHECK(failed_context.checkpoint_data().empty());
    runtime::RunContext context("hybrid-instance", "language");
    auto result = language.invoke("middle", "root", {{"value", {1}}}, context);
    CAPTURE(result.ok() ? std::string{} : result.status().message());
    REQUIRE(result.ok());
    REQUIRE(state.snapshot().size() == 1);
    result = language.invoke("middle", "root", {{"value", {2}}}, context);
    REQUIRE(result.ok());
    REQUIRE(state.snapshot().size() == 1);
    CHECK(state.snapshot().begin()->second == runtime::RunContext::DataPayload{2});
}

TEST_CASE("rollback data erasure matches exact node identities",
          "[language][runtime][frames][defensive]") {
    runtime::RunContext context("erase", "language");
    context.put_data("frame::node", "value", "bytes.v1", "bytes", {1});
    context.put_data("frame::node.other", "value", "bytes.v1", "bytes", {2});
    const auto branch =
        runtime::ContextAddress::root().child(runtime::ContextSegmentKind::kBranch, "then");
    REQUIRE(branch.ok());
    context.put_data(branch.value(), "frame::node", "value", "bytes.v1", "bytes", {3});
    context.erase_node_data({"frame::node"});
    CHECK(context.checkpoint_data().size() == 1);
    CHECK(context.get_data("frame::node.other", "value", "bytes.v1", "bytes") ==
          runtime::RunContext::DataPayload{2});
}

TEST_CASE("repeated nested callable assets have separate mutable instances",
          "[language][runtime][frames][state]") {
    auto parent = calling_callable("parent", "leaf");
    auto second = parent.nodes[1];
    second.node_id = "second";
    parent.nodes.insert(parent.nodes.end() - 1, second);
    parent.topological_order = {"entry", "child", "second", "return"};
    parent.edges.push_back(edge("second-input", "entry", "value", "second", "value"));
    compiler::LanguageProgram program;
    program.callables = {parent, stateful_callable("leaf")};
    runtime::NodeExecutorRegistry executors;
    runtime::LanguageStateStore state;
    runtime::RunContext context("instances", "language");
    runtime::BlueprintLanguageRuntime language(program, executors, nullptr, state);
    REQUIRE(language.invoke("parent", "root", {{"value", {1}}}, context).ok());
    REQUIRE(state.snapshot().size() == 2);
    REQUIRE(language.invoke("parent", "root", {{"value", {2}}}, context).ok());
    REQUIRE(state.snapshot().size() == 2);
    for (const auto& [key, value] : state.snapshot()) {
        CHECK_FALSE(key.run_id.empty());
        CHECK_FALSE(key.state_id.empty());
        CHECK(value == runtime::RunContext::DataPayload{2});
    }
}

TEST_CASE(
    "nested continuation persists and resumes in a fresh RunContext without replaying effects",
    "[language][runtime][checkpoint]") {
    auto leaf = stateful_callable("leaf");
    compiler::PlanNode pause;
    pause.node_id = "pause";
    pause.manifest_node_id = "test.persist.pause";
    leaf.nodes.insert(leaf.nodes.end() - 1, pause);
    leaf.topological_order = {"entry", "write", "pause", "return"};
    compiler::LanguageProgram program;
    program.digest = "checkpoint-program";
    program.callables = {calling_callable("parent", "middle"), calling_callable("middle", "leaf"),
                         leaf};
    runtime::NodeExecutorRegistry executors;
    unsigned calls = 0;
    REQUIRE(executors.register_executor("test.persist.pause", [&](const auto&, auto& context) {
        ++calls;
        context.request_pause("persist nested call stack");
    }));
    runtime::LanguageStateStore initial_state;
    runtime::RunContext initial("source-run", "language");
    runtime::BlueprintLanguageRuntime first(program, executors, nullptr, initial_state);
    const auto paused = first.invoke("parent", "root", {{"value", {8}}}, initial);
    REQUIRE(paused.ok());
    REQUIRE(paused.value().paused);
    REQUIRE_FALSE(paused.value().checkpoint_json.empty());
    CHECK(initial_state.snapshot().empty());
    CHECK(initial.checkpoint_data().empty());
    auto checkpoint = runtime::parse_language_checkpoint(paused.value().checkpoint_json);
    REQUIRE(checkpoint.ok());
    CHECK(checkpoint.value().frames.size() == 3);
    CHECK_FALSE(checkpoint.value().pending_state.empty());
    CHECK(checkpoint.value().frames.back().next_node == 3);
    runtime::LanguageStateStore resumed_state;
    runtime::RunContext resumed("new-run", "language");
    runtime::BlueprintLanguageRuntime second(program, executors, nullptr, resumed_state);
    const auto result = second.resume(paused.value().checkpoint_json, resumed);
    if (!result.ok()) INFO(result.status().message());
    REQUIRE(result.ok());
    CHECK_FALSE(result.value().paused);
    CHECK(result.value().outputs.at("result") == runtime::RunContext::DataPayload{8});
    CHECK(calls == 1);
    REQUIRE(resumed_state.snapshot().size() == 1);
    CHECK(resumed_state.snapshot().begin()->first.run_id.value() == "new-run");
    auto changed = program;
    changed.callables.back().nodes.front().outputs.front().type_id = "different";
    runtime::RunContext drift("drift", "language");
    runtime::LanguageStateStore drift_state;
    runtime::BlueprintLanguageRuntime incompatible(changed, executors, nullptr, drift_state);
    const auto refused = incompatible.resume(paused.value().checkpoint_json, drift);
    CHECK_FALSE(refused.ok());
    CHECK(drift.checkpoint_data().empty());
    CHECK(drift_state.snapshot().empty());
    checkpoint.value().frames.back().next_node = 100000;
    const auto corrupted = runtime::serialize_language_checkpoint(checkpoint.value());
    REQUIRE(corrupted.ok());
    runtime::RunContext invalid("invalid", "language");
    CHECK_FALSE(second.resume(corrupted.value(), invalid).ok());
    CHECK(invalid.checkpoint_data().empty());
    checkpoint.value().frames.back().next_node = 3;
    checkpoint.value().frames.back().owned_node_begin = 0;
    const auto wrong_owner = runtime::serialize_language_checkpoint(checkpoint.value());
    REQUIRE(wrong_owner.ok());
    CHECK_FALSE(second.resume(wrong_owner.value(), invalid).ok());
    CHECK(invalid.checkpoint_data().empty());
    auto old = nlohmann::json::parse(paused.value().checkpoint_json);
    old["version"] = 0;
    CHECK_FALSE(runtime::parse_language_checkpoint(old.dump()).ok());
}

TEST_CASE("hybrid and dataflow frames persist one explicit nested continuation stack",
          "[language][runtime][hybrid][checkpoint]") {
    auto leaf = stateful_callable("leaf");
    compiler::PlanNode pause;
    pause.node_id = "pause";
    pause.manifest_node_id = "test.nested.pause";
    leaf.nodes.insert(leaf.nodes.end() - 1, pause);
    leaf.topological_order = {"entry", "write", "pause", "return"};
    compiler::LanguageProgram program;
    program.digest = "mixed-program";
    program.callables = {calling_callable("parent", "middle"),
                         hybrid_calling_callable("middle", "leaf"), leaf};
    runtime::NodeExecutorRegistry executors;
    unsigned calls = 0;
    REQUIRE(executors.register_executor("test.nested.pause", [&](const auto&, auto& context) {
        ++calls;
        context.request_pause("nested");
    }));
    runtime::LanguageStateStore state;
    runtime::RunContext context("mixed-source", "language");
    runtime::BlueprintLanguageRuntime language(program, executors, nullptr, state);
    const auto paused = language.invoke("parent", "root", {{"value", {5}}}, context);
    REQUIRE(paused.ok());
    REQUIRE(paused.value().paused);
    auto checkpoint = runtime::parse_language_checkpoint(paused.value().checkpoint_json);
    REQUIRE(checkpoint.ok());
    REQUIRE(checkpoint.value().frames.size() == 3);
    REQUIRE_FALSE(checkpoint.value().frames[1].hybrid_checkpoint_json.empty());
    auto hybrid =
        runtime::parse_hybrid_checkpoint(checkpoint.value().frames[1].hybrid_checkpoint_json);
    REQUIRE(hybrid.ok());
    CHECK(hybrid.value().pending_call.has_value());
    CHECK(hybrid.value().version == 5);
    runtime::LanguageStateStore new_state;
    runtime::RunContext resumed("mixed-resumed", "language");
    runtime::BlueprintLanguageRuntime new_language(program, executors, nullptr, new_state);
    const auto result = new_language.resume(paused.value().checkpoint_json, resumed);
    CAPTURE(result.ok() ? std::string{} : result.status().message());
    REQUIRE(result.ok());
    CHECK_FALSE(result.value().paused);
    CHECK(result.value().outputs.at("result") == runtime::RunContext::DataPayload{5});
    CHECK(calls == 1);
    CHECK(new_state.snapshot().size() == 1);
}

TEST_CASE("top-level hybrid snapshot carries and resumes its suspended language frames",
          "[language][runtime][hybrid][checkpoint][integration]") {
    auto leaf = stateful_callable("leaf");
    compiler::PlanNode pause;
    pause.node_id = "pause";
    pause.manifest_node_id = "test.outer.pause";
    leaf.nodes.insert(leaf.nodes.end() - 1, pause);
    leaf.topological_order = {"entry", "write", "pause", "return"};
    compiler::LanguageProgram program;
    program.root_asset_id = "root";
    program.digest = "outer-program";
    for (auto& node : leaf.nodes) node.plugin_id = "test.language";
    program.callables = {leaf};
    const auto top = hybrid_calling_callable("top", "leaf");
    compiler::ExecutionPlan plan;
    plan.id = "top-plan";
    plan.graph_id = "top";
    plan.version = 4;
    plan.context_schema_version = 1;
    plan.execution_model = blueprint::GraphExecutionModel::kHybridToken;
    plan.nodes = top.nodes;
    plan.edges = top.edges;
    plan.topological_order = top.topological_order;
    plan.control_flow = top.control_flow;
    plan.language = program;
    runtime::NodeExecutorRegistry executors;
    unsigned calls = 0;
    REQUIRE(executors.register_executor("test.outer.pause", [&](const auto&, auto& context) {
        ++calls;
        context.request_pause("outer");
    }));
    runtime::LanguageStateStore state;
    runtime::RunContext context("outer-source", "language");
    context.put_data("entry", "value", "bytes.v1", "bytes", {3});
    const auto directory =
        std::filesystem::temp_directory_path() /
        ("openocean-language-resume-" +
         std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    std::filesystem::create_directories(directory);
    context.set_run_snapshot_path(directory / "run.json");
    runtime::BlueprintLanguageRuntime language(program, executors, nullptr, state);
    runtime::HybridTokenExecutor engine(&executors, nullptr, &language);
    SECTION("missing callable identity is refused before execution") {
        plan.language.callables.front().nodes.front().plugin_id.clear();
        const auto rejected = engine.execute(plan, context);
        CHECK_FALSE(rejected.all_succeeded);
        CHECK(rejected.paused == 0);
        CHECK(calls == 0);
        CHECK(state.snapshot().empty());
        std::filesystem::remove_all(directory);
        return;
    }
    SECTION("complete callable identity supports pause and resume") {}
    const auto paused = engine.execute(plan, context);
    std::string pause_diagnostics;
    for (const auto& diagnostic : context.diagnostic_sink().collect_all())
        pause_diagnostics += diagnostic.message + "\n";
    INFO(pause_diagnostics);
    REQUIRE(paused.paused == 1);
    auto checkpoint =
        runtime::read_hybrid_checkpoint(directory / "run.json.hybrid_checkpoint.json");
    REQUIRE(checkpoint.ok());
    REQUIRE(checkpoint.value().pending_call.has_value());
    REQUIRE_FALSE(checkpoint.value().language_checkpoint_json.empty());
    const auto serialized = runtime::serialize_hybrid_checkpoint(checkpoint.value());
    REQUIRE(serialized.ok());
    runtime::RunContext resumed("outer-resumed", "language");
    runtime::ResumeCheckpoint resume;
    resume.checkpoint_id = "nested";
    resume.hybrid_checkpoint_json = serialized.value();
    resumed.set_resume_checkpoint(resume);
    runtime::LanguageStateStore new_state;
    runtime::BlueprintLanguageRuntime new_language(program, executors, nullptr, new_state);
    runtime::HybridTokenExecutor new_engine(&executors, nullptr, &new_language);
    const auto result = new_engine.execute(plan, resumed);
    for (const auto& diagnostic : resumed.diagnostic_sink().collect_all()) INFO(diagnostic.message);
    CHECK(result.all_succeeded);
    CHECK(result.paused == 0);
    CHECK(calls == 1);
    CHECK(resumed.get_data("return", "result", "bytes.v1", "bytes") ==
          runtime::RunContext::DataPayload{3});
    CHECK(new_state.snapshot().size() == 1);
    std::filesystem::remove_all(directory);
}

TEST_CASE("resumed failed child rolls back its state and follows a typed recovery outlet",
          "[language][runtime][hybrid][checkpoint][recovery]") {
    auto leaf = stateful_callable("leaf");
    compiler::PlanNode pause;
    pause.node_id = "pause";
    pause.manifest_node_id = "test.recovery.pause";
    compiler::PlanNode fail;
    fail.node_id = "explode";
    fail.manifest_node_id = "test.recovery.fail";
    auto nested = calling_callable("unused", "grandchild").nodes[1];
    nested.node_id = "nested";
    leaf.nodes.insert(leaf.nodes.end() - 1, {nested, pause, fail});
    leaf.edges.push_back(edge("nested-input", "entry", "value", "nested", "value"));
    leaf.topological_order = {"entry", "write", "nested", "pause", "explode", "return"};
    auto middle = hybrid_calling_callable("middle", "leaf");
    auto failure = middle.nodes[1].outputs.back();
    failure.pin_id = "problem";
    failure.exec.outcome_class = blueprint::ExecOutcomeClass::kFailure;
    middle.nodes[1].outputs.push_back(failure);
    compiler::PlanNode recover;
    recover.node_id = "recover";
    recover.manifest_node_id = "test.recovery.value";
    recover.plugin_id = "test.language";
    recover.plugin_version = "1.0.0";
    recover.inputs = {middle.nodes[1].inputs.back()};
    recover.outputs = {pin("result"), middle.nodes[1].outputs[1]};
    middle.nodes.insert(middle.nodes.end() - 1, recover);
    middle.control_flow.successors.push_back({.edge_id = "failed-recover",
                                              .source_node_id = "child",
                                              .source_pin_id = "problem",
                                              .target_node_id = "recover",
                                              .target_pin_id = "in"});
    // Both terminal routes deliberately avoid reading the failed child's output.
    middle.nodes.back().inputs.erase(middle.nodes.back().inputs.begin());
    middle.edges.erase(middle.edges.begin() + 1);
    middle.public_bindings.back().internal_node_id = "recover";
    middle.control_flow.successors.push_back({.edge_id = "recovered-return",
                                              .source_node_id = "recover",
                                              .source_pin_id = "out",
                                              .target_node_id = "return",
                                              .target_pin_id = "in"});
    middle.topological_order = {"entry", "child", "recover", "return"};
    compiler::LanguageProgram program;
    program.digest = "recover-program";
    program.callables = {calling_callable("parent", "middle"), middle, leaf,
                         stateful_callable("grandchild")};
    runtime::NodeExecutorRegistry executors;
    unsigned calls = 0;
    REQUIRE(executors.register_executor("test.recovery.pause", [&](const auto&, auto& context) {
        ++calls;
        context.request_pause("recover");
    }));
    REQUIRE(executors.register_executor("test.recovery.fail", [](const auto&, auto&) {
        throw std::runtime_error("deep failure");
    }));
    REQUIRE(executors.register_executor("test.recovery.value", [](const auto& node, auto& context) {
        context.put_data(node.node_id, "result", "bytes.v1", "bytes", {42});
    }));
    runtime::LanguageStateStore initial_state;
    runtime::RunContext initial("recovery-source", "language");
    runtime::BlueprintLanguageRuntime first(program, executors, nullptr, initial_state);
    auto paused = first.invoke("parent", "root", {{"value", {9}}}, initial);
    CAPTURE(paused.ok() ? std::string{} : paused.status().message());
    REQUIRE(paused.ok());
    REQUIRE(paused.value().paused);
    runtime::LanguageStateStore state;
    runtime::RunContext resumed("recovery-target", "language");
    runtime::BlueprintLanguageRuntime second(program, executors, nullptr, state);
    auto result = second.resume(paused.value().checkpoint_json, resumed);
    CAPTURE(result.ok() ? std::string{} : result.status().message());
    REQUIRE(result.ok());
    CHECK_FALSE(result.value().paused);
    CHECK(result.value().outputs.at("result") == runtime::RunContext::DataPayload{42});
    CHECK(result.value().completed_with_recovery);
    CHECK(calls == 1);
    CHECK(state.snapshot().empty());
    for (const auto& [key, bytes] : resumed.checkpoint_data()) {
        (void)bytes;
        CHECK(resumed.node_provenance_attributes(key.endpoint.node_id.value())
                  .at("language.call_site_path") != "root/child/child");
    }
    CHECK(second.failure_location().asset_id == "leaf");
    CHECK(second.failure_location().call_site_path == "root/child/child");
    CHECK(second.failure_location().node_id == "explode");
    CHECK(resumed.node_provenance_attributes(runtime_node(resumed, "root/child", "child"))
              .at("control.failure.outcome") == "problem");
}

TEST_CASE("a resumed unhandled failure publishes neither outputs nor staged state",
          "[language][runtime][checkpoint][rollback]") {
    auto leaf = stateful_callable("leaf");
    compiler::PlanNode pause;
    pause.node_id = "pause";
    pause.manifest_node_id = "test.rollback.pause";
    compiler::PlanNode fail;
    fail.node_id = "fail";
    fail.manifest_node_id = "test.rollback.fail";
    leaf.nodes.insert(leaf.nodes.end() - 1, {pause, fail});
    leaf.topological_order = {"entry", "write", "pause", "fail", "return"};
    compiler::LanguageProgram program;
    program.callables = {calling_callable("parent", "leaf"), leaf};
    runtime::NodeExecutorRegistry executors;
    REQUIRE(executors.register_executor("test.rollback.pause", [](const auto&, auto& context) {
        context.request_pause("persist");
    }));
    REQUIRE(executors.register_executor("test.rollback.fail", [](const auto&, auto&) {
        throw std::runtime_error("resume fails");
    }));
    runtime::LanguageStateStore state;
    runtime::RunContext source("rollback-source", "language");
    runtime::BlueprintLanguageRuntime first(program, executors, nullptr, state);
    auto paused = first.invoke("parent", "root", {{"value", {9}}}, source);
    REQUIRE(paused.ok());
    REQUIRE(paused.value().paused);
    runtime::LanguageStateStore new_state;
    runtime::RunContext target("rollback-target", "language");
    target.put_data("unrelated", "value", "bytes.v1", "bytes", {7});
    runtime::BlueprintLanguageRuntime second(program, executors, nullptr, new_state);
    auto result = second.resume(paused.value().checkpoint_json, target);
    CHECK_FALSE(result.ok());
    CHECK(new_state.snapshot().empty());
    CHECK(target.checkpoint_data().size() == 1);
    CHECK(target.get_data("unrelated", "value", "bytes.v1", "bytes") ==
          runtime::RunContext::DataPayload{7});
    CHECK(second.failure_location().asset_id == "leaf");
    CHECK(second.failure_location().node_id == "fail");
}

TEST_CASE("a success outlet literally named failed follows its declared semantics",
          "[language][runtime][hybrid][outcome]") {
    auto middle = hybrid_calling_callable("middle", "leaf");
    middle.nodes[1].outputs.back().pin_id = "failed";
    middle.nodes[1].outputs.back().exec.outcome_class = blueprint::ExecOutcomeClass::kSuccess;
    middle.nodes[1].outputs.back().exec.outcome_id = "ready";
    middle.control_flow.successors.back().source_pin_id = "failed";
    compiler::LanguageProgram program;
    program.callables = {middle, identity_callable("leaf")};
    runtime::NodeExecutorRegistry executors;
    runtime::LanguageStateStore state;
    runtime::BlueprintLanguageRuntime language(program, executors, nullptr, state);
    runtime::RunContext context("typed-success", "language");
    const auto result = language.invoke("middle", "root", {{"value", {4}}}, context);
    CAPTURE(result.ok() ? std::string{} : result.status().message());
    REQUIRE(result.ok());
    CHECK_FALSE(result.value().completed_with_recovery);
    CHECK(result.value().outputs.at("result") == runtime::RunContext::DataPayload{4});
}

TEST_CASE("mixed hybrid and dataflow nesting uses the bounded continuation stack",
          "[language][runtime][hybrid][frames]") {
    compiler::LanguageProgram program;
    program.digest = "mixed-depth";
    for (unsigned index = 0; index < 63; ++index) {
        const auto id = "f" + std::to_string(index);
        const auto child = "f" + std::to_string(index + 1);
        program.callables.push_back(index % 2 == 0 ? hybrid_calling_callable(id, child)
                                                   : calling_callable(id, child));
    }
    program.callables.push_back(identity_callable("f63"));
    runtime::NodeExecutorRegistry executors;
    runtime::LanguageStateStore state;
    runtime::BlueprintLanguageRuntime language(program, executors, nullptr, state);
    runtime::RunContext context("mixed-depth", "language");
    const auto result = language.invoke("f0", "root", {{"value", {6}}}, context);
    CAPTURE(result.ok() ? std::string{} : result.status().message());
    REQUIRE(result.ok());
    CHECK(result.value().outputs.at("result") == runtime::RunContext::DataPayload{6});
}

TEST_CASE("invocation runtimes run independent instances concurrently with isolated diagnostics",
          "[language][runtime][parallel]") {
    auto callable = stateful_callable("work");
    compiler::PlanNode wait;
    wait.node_id = "wait";
    wait.manifest_node_id = "test.parallel.wait";
    callable.nodes.insert(callable.nodes.end() - 1, wait);
    callable.topological_order = {"entry", "write", "wait", "return"};
    compiler::LanguageProgram program;
    program.callables = {callable};
    runtime::NodeExecutorRegistry executors;
    std::mutex mutex;
    std::condition_variable entered;
    unsigned active = 0, peak = 0;
    REQUIRE(executors.register_executor("test.parallel.wait", [&](const auto&, auto&) {
        std::unique_lock lock(mutex);
        ++active;
        peak = std::max(peak, active);
        entered.notify_all();
        (void)entered.wait_for(lock, std::chrono::seconds(2), [&] { return peak == 2; });
        --active;
    }));
    runtime::LanguageStateStore state;
    runtime::BlueprintLanguageRuntime factory(program, executors, nullptr, state);
    auto left = factory.make_invocation_runtime();
    auto right = factory.make_invocation_runtime();
    runtime::RunContext left_context("parallel", "language"), right_context("parallel", "language");
    std::optional<Result<runtime::LanguageInvocationResult>> left_result, right_result;
    std::thread first(
        [&] { left_result = left->invoke("work", "root/left", {{"value", {1}}}, left_context); });
    std::thread second([&] {
        right_result = right->invoke("work", "root/right", {{"value", {2}}}, right_context);
    });
    first.join();
    second.join();
    REQUIRE(left_result.has_value());
    REQUIRE(right_result.has_value());
    REQUIRE(left_result->ok());
    REQUIRE(right_result->ok());
    CHECK(peak == 2);
    CHECK(state.snapshot().size() == 2);
    CHECK(left_result->value().outputs.at("result") == runtime::RunContext::DataPayload{1});
    CHECK(right_result->value().outputs.at("result") == runtime::RunContext::DataPayload{2});
    runtime::LanguageSourceLocation source;
    runtime::RunContext invalid("invalid", "language");
    CHECK_FALSE(left->invoke("work", "root/missing", {}, invalid, &source).ok());
    CHECK(source.asset_id == "work");
    CHECK(source.call_site_path == "root/missing");
    CHECK(source.node_id == "entry");
}

TEST_CASE("concurrent frame checkpoint restores preserve other instances and live data",
          "[language][runtime][parallel][checkpoint][isolation]") {
    auto callable = stateful_callable("work");
    compiler::PlanNode pause;
    pause.node_id = "pause";
    pause.manifest_node_id = "test.isolation.pause";
    compiler::PlanNode after;
    after.node_id = "after";
    after.manifest_node_id = "test.isolation.after";
    callable.nodes.insert(callable.nodes.end() - 1, {pause, after});
    callable.topological_order = {"entry", "write", "pause", "after", "return"};
    compiler::LanguageProgram program;
    program.digest = "isolation";
    program.callables = {callable};
    bool pause_enabled = false, concurrent_restore = false;
    std::mutex mutex;
    std::condition_variable entered;
    unsigned active = 0, peak = 0;
    runtime::NodeExecutorRegistry executors;
    REQUIRE(executors.register_executor("test.isolation.pause", [&](const auto&, auto& context) {
        if (pause_enabled) context.request_pause("own frames only");
    }));
    REQUIRE(
        executors.register_executor("test.isolation.after", [&](const auto& node, auto& context) {
            if (!concurrent_restore) return;
            context.put_data("live_other_node", "value", "bytes.v1", "bytes", {88});
            std::unique_lock lock(mutex);
            ++active;
            peak = std::max(peak, active);
            entered.notify_all();
            (void)entered.wait_for(lock, std::chrono::seconds(2), [&] { return peak == 2; });
            --active;
            if (context.node_provenance_attributes(node.node_id).at("language.call_site_path") ==
                "root/right")
                throw std::runtime_error("right failed after restore");
        }));
    runtime::LanguageStateStore source_state;
    runtime::BlueprintLanguageRuntime source_factory(program, executors, nullptr, source_state);
    auto source_left = source_factory.make_invocation_runtime();
    auto source_right = source_factory.make_invocation_runtime();
    runtime::RunContext left_context("source", "language"), right_context("source", "language");
    REQUIRE(source_left->invoke("work", "root/left", {{"value", {1}}}, left_context).ok());
    REQUIRE(source_right->invoke("work", "root/right", {{"value", {2}}}, right_context).ok());
    pause_enabled = true;
    auto left_pause = source_left->invoke("work", "root/left", {{"value", {9}}}, left_context);
    auto right_pause = source_right->invoke("work", "root/right", {{"value", {10}}}, right_context);
    REQUIRE(left_pause.ok());
    REQUIRE(left_pause.value().paused);
    REQUIRE(right_pause.ok());
    REQUIRE(right_pause.value().paused);
    auto left_checkpoint = runtime::parse_language_checkpoint(left_pause.value().checkpoint_json);
    auto right_checkpoint = runtime::parse_language_checkpoint(right_pause.value().checkpoint_json);
    REQUIRE(left_checkpoint.ok());
    REQUIRE(right_checkpoint.ok());
    REQUIRE(left_checkpoint.value().committed_state.size() == 1);
    REQUIRE(right_checkpoint.value().committed_state.size() == 1);
    for (const auto& [key, payload] : left_checkpoint.value().scoped_data) {
        (void)payload;
        CHECK(left_context.node_provenance_attributes(key.endpoint.node_id.value())
                  .at("language.call_site_path") != "root/right");
    }
    pause_enabled = false;
    runtime::LanguageStateStore target_state;
    runtime::RunContext target("target", "language");
    runtime::BlueprintLanguageRuntime target_factory(program, executors, nullptr, target_state);
    REQUIRE(target_factory.invoke("work", "root/unrelated", {{"value", {55}}}, target).ok());
    target.put_data("already_present", "value", "bytes.v1", "bytes", {77});
    auto target_left = target_factory.make_invocation_runtime();
    auto target_right = target_factory.make_invocation_runtime();
    concurrent_restore = true;
    std::optional<Result<runtime::LanguageInvocationResult>> left_result, right_result;
    runtime::LanguageSourceLocation left_error, right_error;
    std::thread first([&] {
        left_result = target_left->resume(left_pause.value().checkpoint_json, target, &left_error);
    });
    std::thread second([&] {
        right_result =
            target_right->resume(right_pause.value().checkpoint_json, target, &right_error);
    });
    first.join();
    second.join();
    REQUIRE(left_result.has_value());
    REQUIRE(right_result.has_value());
    REQUIRE(left_result->ok());
    CHECK_FALSE(right_result->ok());
    CHECK(peak == 2);
    CHECK(left_result->value().outputs.at("result") == runtime::RunContext::DataPayload{9});
    CHECK(target.get_data("already_present", "value", "bytes.v1", "bytes") ==
          runtime::RunContext::DataPayload{77});
    CHECK(target.get_data("live_other_node", "value", "bytes.v1", "bytes") ==
          runtime::RunContext::DataPayload{88});
    CHECK(target.has_data(runtime_node(target, "root/left", "return", 1), "result", "bytes.v1",
                          "bytes"));
    CHECK_FALSE(target.has_data(runtime_node(target, "root/right", "entry", 1), "value", "bytes.v1",
                                "bytes"));
    REQUIRE(target_state.snapshot().size() == 3);
    std::multiset<runtime::RunContext::DataPayload> states;
    for (const auto& [key, value] : target_state.snapshot()) {
        CHECK(key.run_id.value() == "target");
        states.insert(value);
    }
    CHECK(states == std::multiset<runtime::RunContext::DataPayload>{{9}, {2}, {55}});
    CHECK(right_error.asset_id == "work");
    CHECK(right_error.call_site_path == "root/right");
    CHECK(right_error.node_id == "after");
    // An integrity-valid checkpoint may still not claim another instance's state.
    left_checkpoint.value().committed_state.insert(right_checkpoint.value().committed_state.begin(),
                                                   right_checkpoint.value().committed_state.end());
    auto forged = runtime::serialize_language_checkpoint(left_checkpoint.value());
    REQUIRE(forged.ok());
    runtime::RunContext invalid("invalid", "language");
    CHECK_FALSE(target_left->resume(forged.value(), invalid).ok());
    CHECK(invalid.checkpoint_data().empty());
    auto foreign_nodes = runtime::parse_language_checkpoint(left_pause.value().checkpoint_json);
    REQUIRE(foreign_nodes.ok());
    foreign_nodes.value().owned_node_ids.push_back("live_other_node");
    auto foreign = runtime::serialize_language_checkpoint(foreign_nodes.value());
    REQUIRE(foreign.ok());
    CHECK_FALSE(target_left->resume(foreign.value(), target).ok());
    CHECK(target.get_data("live_other_node", "value", "bytes.v1", "bytes") ==
          runtime::RunContext::DataPayload{88});
}

TEST_CASE("owned checkpoint data rejects out of scope keys without touching live values",
          "[language][runtime][checkpoint][isolation]") {
    runtime::RunContext context("owned", "language");
    context.put_data("owned", "value", "bytes.v1", "bytes", {1});
    context.put_data("owned.other", "value", "bytes.v1", "bytes", {2});
    const auto saved = context.checkpoint_node_data({"owned"});
    REQUIRE(saved.size() == 1);
    CHECK_FALSE(context.restore_node_checkpoint_data({"owned"}, context.checkpoint_data()).ok());
    CHECK(context.checkpoint_data().size() == 2);
    context.put_data("owned.other", "value", "bytes.v1", "bytes", {3});
    REQUIRE(context.restore_node_checkpoint_data({"owned"}, saved).ok());
    CHECK(context.get_data("owned.other", "value", "bytes.v1", "bytes") ==
          runtime::RunContext::DataPayload{3});
}

namespace {
compiler::CompiledCallable inspect_callable(bool hybrid) {
    auto callable = identity_callable("inspect");
    callable.signature.kind = blueprint::CallableKind::kProcedure;
    compiler::PlanNode inspect;
    inspect.node_id = "inspect";
    inspect.manifest_node_id = "Builtin.Sink.PlotPreview";
    inspect.inputs = {pin("data")};
    inspect.outputs = {pin("summary")};
    callable.nodes.insert(callable.nodes.begin() + 1, inspect);
    callable.edges = {edge("inspect-input", "entry", "value", "inspect", "data"),
                      edge("summary", "inspect", "summary", "return", "result")};
    callable.topological_order = {"entry", "inspect", "return"};
    if (hybrid) {
        auto exec = [](std::string id) {
            auto value = pin(std::move(id));
            value.kind = blueprint::PinKind::kExec;
            value.schema_id.clear();
            value.type_id.clear();
            return value;
        };
        callable.execution_model = blueprint::GraphExecutionModel::kHybridToken;
        callable.nodes.front().language.kind = blueprint::LanguageNodeKind::kNone;
        callable.nodes.front().control.kind = blueprint::ControlNodeKind::kEntry;
        callable.nodes.front().outputs.push_back(exec("out"));
        callable.nodes[1].inputs.push_back(exec("in"));
        callable.nodes[1].outputs.push_back(exec("out"));
        callable.nodes.back().language.kind = blueprint::LanguageNodeKind::kNone;
        callable.nodes.back().control.kind = blueprint::ControlNodeKind::kReturn;
        callable.nodes.back().inputs.push_back(exec("in"));
        callable.control_flow.entry_node_id = "entry";
        callable.control_flow.successors = {{.edge_id = "enter",
                                             .source_node_id = "entry",
                                             .source_pin_id = "out",
                                             .target_node_id = "inspect",
                                             .target_pin_id = "in"},
                                            {.edge_id = "leave",
                                             .source_node_id = "inspect",
                                             .source_pin_id = "out",
                                             .target_node_id = "return",
                                             .target_pin_id = "in"}};
        callable.public_bindings = hybrid_calling_callable("bindings", "unused").public_bindings;
    }
    for (auto& node : callable.nodes) {
        node.plugin_id = "test.language";
        node.plugin_version = "1.0.0";
    }
    return callable;
}
}  // namespace

TEST_CASE("nested builtins receive frame-owned data bindings in dataflow and hybrid activation",
          "[language][runtime][builtin][integration]") {
    for (const bool hybrid : {false, true}) {
        compiler::LanguageProgram program;
        program.callables = {calling_callable("parent", "inspect"), inspect_callable(hybrid)};
        runtime::NodeExecutorRegistry executors;
        REQUIRE(nodes::install_builtin_node_executors(executors).ok());
        runtime::LanguageStateStore state;
        runtime::RunContext context("builtin", "language");
        context.set_data_input_bindings("outside",
                                        {{"in", "external", "out", "bytes.v1", "bytes", "bytes"}});
        runtime::BlueprintLanguageRuntime language(program, executors, nullptr, state);
        auto result =
            language.invoke("parent", "root", {{"value", {'[', '1', ',', '2', ']'}}}, context);
        CAPTURE(hybrid, result.ok() ? std::string{} : result.status().message());
        REQUIRE(result.ok());
        const auto& payload = result.value().outputs.at("result");
        const auto summary = nlohmann::json::parse(payload.begin(), payload.end());
        CHECK(summary.at("kind") == "plot_preview");
        CHECK(summary.at("item_count") == 2);
        CHECK(context.data_input_bindings(runtime_node(context, "root/child", "inspect")).empty());
        CHECK(context.data_input_bindings(runtime_node(context, "root", "child")).empty());
        CHECK(context.data_input_bindings("outside").size() == 1);
    }
}

TEST_CASE("checkpoint restores builtin bindings and failing frames clean only their own entries",
          "[language][runtime][builtin][checkpoint]") {
    auto callable = inspect_callable(false);
    compiler::PlanNode pause;
    pause.node_id = "pause";
    pause.manifest_node_id = "test.builtin.pause";
    callable.nodes.insert(callable.nodes.begin() + 1, pause);
    callable.topological_order = {"entry", "pause", "inspect", "return"};
    compiler::LanguageProgram program;
    program.callables = {calling_callable("parent", "inspect"), callable};
    runtime::NodeExecutorRegistry executors;
    REQUIRE(nodes::install_builtin_node_executors(executors).ok());
    REQUIRE(executors.register_executor("test.builtin.pause", [](const auto&, auto& context) {
        context.request_pause("before builtin");
    }));
    runtime::LanguageStateStore state;
    runtime::RunContext source("builtin-source", "language");
    runtime::BlueprintLanguageRuntime first(program, executors, nullptr, state);
    auto paused = first.invoke("parent", "root", {{"value", {'[', '1', ']'}}}, source);
    REQUIRE(paused.ok());
    REQUIRE(paused.value().paused);
    CHECK(source.data_input_bindings(runtime_node(source, "root/child", "inspect")).empty());
    runtime::RunContext target("builtin-target", "language");
    target.set_data_input_bindings("outside",
                                   {{"in", "external", "out", "bytes.v1", "bytes", "bytes"}});
    auto resumed_runtime = first.make_invocation_runtime();
    auto resumed = resumed_runtime->resume(paused.value().checkpoint_json, target);
    CAPTURE(resumed.ok() ? std::string{} : resumed.status().message());
    REQUIRE(resumed.ok());
    const auto& payload = resumed.value().outputs.at("result");
    CHECK(nlohmann::json::parse(payload.begin(), payload.end()).at("item_count") == 1);
    CHECK(target.data_input_bindings(runtime_node(target, "root/child", "inspect")).empty());
    CHECK(target.data_input_bindings("outside").size() == 1);
    runtime::NodeExecutorRegistry bounded;
    nodes::BuiltinRuntimeOptions options;
    options.max_payload_bytes = 2;
    REQUIRE(nodes::install_builtin_node_executors(bounded, options).ok());
    auto fail_program = program;
    fail_program.callables.back() = inspect_callable(false);
    runtime::BlueprintLanguageRuntime failing(fail_program, bounded, nullptr, state);
    auto failed = failing.invoke("parent", "failed", {{"value", {'[', '1', ']'}}}, target);
    CHECK_FALSE(failed.ok());
    CHECK(target.data_input_bindings(runtime_node(target, "failed/child", "inspect")).empty());
    CHECK(target.data_input_bindings("outside").size() == 1);
}

TEST_CASE("frozen nested constants keep distinct asset configuration across frames and restore",
          "[language][runtime][builtin][checkpoint]") {
    for (const bool hybrid : {false, true}) {
        auto make_constant = [&](std::string asset, int value) {
            auto callable = inspect_callable(hybrid);
            callable.asset_id = std::move(asset);
            callable.asset_digest = "constant-" + std::to_string(value);
            auto& constant = callable.nodes[1];
            constant.node_id = "inspect";
            constant.manifest_node_id = hybrid ? "Builtin.Value.Number" : "Builtin.Constant";
            constant.inputs.erase(
                std::remove_if(constant.inputs.begin(), constant.inputs.end(),
                               [](const auto& p) { return p.kind == blueprint::PinKind::kData; }),
                constant.inputs.end());
            constant.outputs.front().pin_id = "value";
            constant.outputs.front().schema_id = "BuiltinValue";
            callable.edges.erase(callable.edges.begin());
            callable.edges.front().from_pin_id = "value";
            callable.edges.front().schema_id = "BuiltinValue";
            callable.edges.front().connection.upstream_schema_id = "BuiltinValue";
            callable.edges.front().connection.downstream_schema_id = "BuiltinValue";
            callable.nodes.back().inputs.front().schema_id = "BuiltinValue";
            callable.signature.parameters.back().schema_id = "BuiltinValue";
            if (hybrid) callable.public_bindings.back().schema_id = "BuiltinValue";
            callable.node_payloads["inspect"] = {{"value", value}};
            return callable;
        };
        compiler::LanguageProgram program;
        program.callables = {make_constant("left", 11), make_constant("right", 22)};
        runtime::NodeExecutorRegistry executors;
        REQUIRE(nodes::install_builtin_node_executors(executors).ok());
        runtime::LanguageStateStore state;
        runtime::BlueprintLanguageRuntime language(program, executors, nullptr, state);
        runtime::RunContext context("constant", "language");
        context.set_fixed_node_payload("outside", {99});
        for (const auto& asset : {std::string("left"), std::string("right")}) {
            auto result = language.invoke(asset, "root/" + asset, {{"value", {1}}}, context);
            CAPTURE(hybrid, asset, result.ok() ? std::string{} : result.status().message());
            REQUIRE(result.ok());
            auto bytes = result.value().outputs.at("result");
            CHECK(nlohmann::json::parse(bytes).at("value") == (asset == "left" ? 11 : 22));
            CHECK_FALSE(
                context.fixed_node_payload(runtime_node(context, "root/" + asset, "inspect"))
                    .has_value());
        }
        CHECK(context.fixed_node_payload("outside") == runtime::RunContext::DataPayload{99});
        if (!hybrid) {
            compiler::PlanNode pause;
            pause.node_id = "pause";
            pause.manifest_node_id = "PauseBeforeConstant";
            program.callables.front().nodes.insert(program.callables.front().nodes.begin() + 1,
                                                   pause);
            program.callables.front().topological_order = {"entry", "pause", "inspect", "return"};
            REQUIRE(executors.register_executor("PauseBeforeConstant", [](const auto&, auto& ctx) {
                ctx.request_pause("before constant");
            }));
            runtime::BlueprintLanguageRuntime pausing(program, executors, nullptr, state);
            auto paused = pausing.invoke("left", "restore", {{"value", {1}}}, context);
            REQUIRE(paused.ok());
            REQUIRE(paused.value().paused);
            CHECK_FALSE(context.fixed_node_payload(runtime_node(context, "restore", "inspect")));
            runtime::RunContext resumed_context("restored-constant", "language");
            auto fresh = pausing.make_invocation_runtime();
            auto resumed = fresh->resume(paused.value().checkpoint_json, resumed_context);
            CAPTURE(resumed.ok() ? std::string{} : resumed.status().message());
            REQUIRE(resumed.ok());
            CHECK(nlohmann::json::parse(resumed.value().outputs.at("result")).at("value") == 11);
            CHECK_FALSE(
                resumed_context.fixed_node_payload(runtime_node(context, "restore", "inspect")));
        }
    }
}

TEST_CASE("Runner nested hybrid frames retain one run lifecycle and explicit internal sources",
          "[language][runtime][runner][events]") {
    compiler::ExecutionPlan plan;
    plan.id = "events-plan";
    plan.graph_id = "events-graph";
    plan.version = 3;
    compiler::PlanNode call;
    call.node_id = "top";
    call.manifest_node_id = "Builtin.Language";
    call.plugin_id = "test.language";
    call.language.kind = blueprint::LanguageNodeKind::kCall;
    call.language.target_asset_id = "middle";
    plan.nodes = {call};
    plan.topological_order = {"top"};
    plan.language.root_asset_id = "root";
    plan.language.digest = "events-program";
    auto middle = hybrid_calling_callable("middle", "inner");
    auto inner = hybrid_calling_callable("inner", "leaf");
    auto leaf = identity_callable("leaf");
    leaf.signature.kind = blueprint::CallableKind::kProcedure;
    for (auto* callable : {&middle, &inner, &leaf}) {
        callable->signature.parameters.clear();
        callable->public_bindings.clear();
        callable->edges.clear();
        for (auto& node : callable->nodes) {
            auto remove_data = [](auto& pins) {
                pins.erase(std::remove_if(
                               pins.begin(), pins.end(),
                               [](const auto& p) { return p.kind == blueprint::PinKind::kData; }),
                           pins.end());
            };
            remove_data(node.inputs);
            remove_data(node.outputs);
        }
    }
    plan.language.callables = {middle, inner, leaf};
    runtime::NodeExecutorRegistry executors;
    api::RunnerRequest request;
    request.precompiled_plan = plan;
    request.node_executors = &executors;
    request.run_id = "nested-events";
    request.workflow_name = "nested-events";
    const auto directory =
        std::filesystem::temp_directory_path() /
        ("oo-nested-events-" +
         std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    request.cache_root = directory / "cache";
    request.snapshot_path = directory / "snapshot.json";
    std::vector<runtime::ExecutionEvent> events;
    request.event_sink = [&](const auto& event) { events.push_back(event); };
    api::Runner runner;
    auto result = runner.run(request);
    for (const auto& d : result.diagnostics) UNSCOPED_INFO(d.message);
    REQUIRE(result.execution.succeeded == 1);
    CHECK(result.execution.failed == 0);
    auto count = [&](auto type) {
        return std::count_if(events.begin(), events.end(),
                             [&](const auto& event) { return event.type == type; });
    };
    CHECK(count(runtime::ExecutionEvent::Type::kRunStarted) == 1);
    CHECK(count(runtime::ExecutionEvent::Type::kRunCompleted) == 1);
    CHECK(count(runtime::ExecutionEvent::Type::kRunFailed) == 0);
    CHECK(std::count_if(events.begin(), events.end(), [](const auto& event) {
              return event.graph_id == "leaf" &&
                     event.type == runtime::ExecutionEvent::Type::kTaskCompleted;
          }) == 2);
    CHECK(events.back().type == runtime::ExecutionEvent::Type::kRunCompleted);
    std::filesystem::remove_all(directory);
    runtime::LanguageStateStore state;
    runtime::RunContext context("source", "language");
    runtime::BlueprintLanguageRuntime language(plan.language, executors, nullptr, state);
    REQUIRE(language.invoke("middle", "root/call", {}, context).ok());
    const auto provenance = context.all_node_provenance_attributes();
    const auto& attrs = provenance.at(runtime_node(context, "root/call/child/child", "return"));
    CHECK(attrs.at("language.asset_id") == "leaf");
    CHECK(attrs.at("language.source_node_id") == "return");
    CHECK(attrs.at("language.parent_frame_id") ==
          provenance.at(runtime_node(context, "root/call/child", "child")).at("language.frame_id"));
    CHECK(attrs.at("language.call_site_path") == "root/call/child/child");
}

TEST_CASE("Retired language and hybrid checkpoint versions fail before content restore",
          "[runtime][structured][checkpoint]") {
    CHECK(runtime::parse_language_checkpoint(
              R"({"format":"openocean.language_execution_checkpoint","version":1})")
              .status()
              .code() == ErrorCode::kPluginVersionMismatch);
    CHECK(runtime::parse_hybrid_checkpoint(
              R"({"format":"openocean.hybrid_execution_checkpoint","version":4})")
              .status()
              .code() == ErrorCode::kPluginVersionMismatch);
}

TEST_CASE("Language frame source rejects negative and exhausted invocation numbers",
          "[runtime][structured][checkpoint]") {
    nlohmann::json source = {{"asset_id", "callable"},
                             {"display_path", "root/call"},
                             {"instance", runtime::ContextAddress::root()},
                             {"invocation", -1}};
    CHECK_THROWS(source.get<runtime::LanguageFrameSource>());
    source["invocation"] = std::numeric_limits<std::uint64_t>::max();
    CHECK_THROWS(source.get<runtime::LanguageFrameSource>());
    source["invocation"] = 0;
    CHECK(source.get<runtime::LanguageFrameSource>().invocation == 0);
}
