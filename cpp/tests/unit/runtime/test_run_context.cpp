/// @file test_run_context.cpp
/// @brief RunContext 的完整测试 — 验证所有基础设施对象聚合正确。

#include <catch2/catch_test_macros.hpp>
#include <stdexcept>
#include <vector>

#include "openocean/diagnostics/diagnostic.hpp"
#include "openocean/runtime/run_context.hpp"

using namespace openocean::runtime;
namespace diagnostics = openocean::diagnostics;

TEST_CASE("RunContext: 构造", "[runtime]") {
    RunContext ctx("run-001", "test-workflow");
    REQUIRE(ctx.run_id() == "run-001");
    REQUIRE(ctx.workflow_name() == "test-workflow");
}

TEST_CASE("RunContext contains throwing event consumers and preserves the delivery failure",
          "[runtime][defensive]") {
    RunContext context("events-run", "events");
    context.set_event_sink(
        [](const ExecutionEvent&) { throw std::runtime_error("consumer failed"); });
    REQUIRE_NOTHROW(context.emit_event(ExecutionEvent{}));
    REQUIRE(context.last_trace_status().is_error());
    REQUIRE(context.last_trace_status().location() == "runtime.events");
    context.set_event_sink([](const ExecutionEvent&) {});
    context.emit_event(ExecutionEvent{});
    REQUIRE(context.finalize_trace().is_error());
}

TEST_CASE("RunContext: task_pool 可用", "[runtime]") {
    RunContext ctx("run-001", "test");
    auto& pool = ctx.task_pool();
    auto task = pool.acquire();
    REQUIRE(task);  // 非空
    task->id = 42;
    REQUIRE(task->id == 42);
}

TEST_CASE("RunContext: resource_manager 可用", "[runtime]") {
    RunContext ctx("run-001", "test");
    auto& rm = ctx.resource_manager();
    auto dir = rm.create_temp_dir("test_");
    REQUIRE_FALSE(dir.empty());
    // 标记清理
    rm.mark_for_cleanup(dir);
    rm.cleanup();
}

TEST_CASE("RunContext: diagnostic_sink 可用", "[runtime]") {
    RunContext ctx("run-001", "test");
    auto& sink = ctx.diagnostic_sink();
    sink.emit(diagnostics::Diagnostic::error("E001", "test error"));
    REQUIRE(sink.count() == 1);
}

TEST_CASE("RunContext: logger 可用且绑定了 run_id", "[runtime]") {
    RunContext ctx("run-001", "test");
    auto& logger = ctx.logger();
    logger.info("hello from test");  // 不应崩溃
}

TEST_CASE("RunContext: 取消令牌初始未取消", "[runtime]") {
    RunContext ctx("run-001", "test");
    auto token = ctx.cancellation_token();
    REQUIRE_FALSE(token.is_cancelled());
}

TEST_CASE("RunContext: request_cancel 传播到令牌", "[runtime]") {
    RunContext ctx("run-001", "test");
    ctx.request_cancel();
    auto token = ctx.cancellation_token();
    REQUIRE(token.is_cancelled());
}

TEST_CASE("RunContext: cache_store 默认空", "[runtime]") {
    RunContext ctx("run-001", "test");
    REQUIRE(ctx.cache_store() == nullptr);
}

TEST_CASE("RunContext: 两独立 RunContext 互不干扰", "[runtime]") {
    RunContext ctx1("run-A", "wf-A");
    RunContext ctx2("run-B", "wf-B");

    ctx1.request_cancel();
    REQUIRE(ctx1.cancellation_token().is_cancelled());
    REQUIRE_FALSE(ctx2.cancellation_token().is_cancelled());

    ctx1.diagnostic_sink().emit(diagnostics::Diagnostic::error("E", "e"));
    REQUIRE(ctx1.diagnostic_sink().count() == 1);
    REQUIRE(ctx2.diagnostic_sink().count() == 0);
}
TEST_CASE("RunContext: cooperative pause records reason checkpoint and resume state",
          "[runtime][unit][defensive]") {
    RunContext ctx("run-pause", "pause-workflow");

    ctx.request_pause("operator requested checkpoint");
    const auto token = ctx.pause_token();

    REQUIRE(ctx.pause_requested());
    REQUIRE(token.is_pause_requested());
    REQUIRE(ctx.pause_reason() == "operator requested checkpoint");
    REQUIRE(ctx.lifecycle_state() == RunLifecycleState::kPausing);

    ctx.mark_paused("checkpoint-42");

    REQUIRE(ctx.lifecycle_state() == RunLifecycleState::kPaused);
    REQUIRE(ctx.pause_checkpoint_id() == "checkpoint-42");
    REQUIRE(token.checkpoint_id() == "checkpoint-42");

    ctx.request_resume();

    REQUIRE_FALSE(ctx.pause_requested());
    REQUIRE(ctx.resume_requested());
    REQUIRE(ctx.lifecycle_state() == RunLifecycleState::kResuming);
}

TEST_CASE("RunContext: cancellation has priority over pause", "[runtime][unit][defensive]") {
    RunContext ctx("run-cancel-priority", "pause-workflow");

    ctx.request_pause("pause first");
    ctx.request_cancel();

    REQUIRE(ctx.cancellation_token().is_cancelled());
    REQUIRE_FALSE(ctx.pause_requested());
    REQUIRE(ctx.lifecycle_state() == RunLifecycleState::kCancelling);

    ctx.request_pause("ignored after cancel");

    REQUIRE_FALSE(ctx.pause_requested());
    REQUIRE(ctx.lifecycle_state() == RunLifecycleState::kCancelling);
}

TEST_CASE("RunContext: resume checkpoint skips completed nodes", "[runtime][unit][defensive]") {
    RunContext ctx("run-resume", "resume-workflow");

    ResumeCheckpoint checkpoint;
    checkpoint.checkpoint_id = "checkpoint-1";
    checkpoint.source_run_id = "paused-run";
    checkpoint.completed_nodes = {"source", "", "source"};
    checkpoint.pending_nodes = {"sink"};
    ctx.set_resume_checkpoint(std::move(checkpoint));

    REQUIRE(ctx.resume_checkpoint_enabled());
    REQUIRE(ctx.lifecycle_state() == RunLifecycleState::kResuming);
    REQUIRE(ctx.should_skip_resume_completed_node("source"));
    REQUIRE_FALSE(ctx.should_skip_resume_completed_node("sink"));
    REQUIRE_FALSE(ctx.should_skip_resume_completed_node(""));

    const auto stored = ctx.resume_checkpoint();
    REQUIRE(stored.has_value());
    REQUIRE(stored->completed_nodes == std::vector<std::string>{"source"});
    REQUIRE(stored->pending_nodes == std::vector<std::string>{"sink"});

    ctx.clear_resume_checkpoint();
    REQUIRE_FALSE(ctx.resume_checkpoint_enabled());
    REQUIRE_FALSE(ctx.should_skip_resume_completed_node("source"));
}

TEST_CASE("RunContext data ownership cannot collide through delimiters", "[runtime][structured]") {
    RunContext context("运行|one", "structured");
    const std::string split(1, '\x1f');
    context.put_data("producer" + split + "left", "right", "schema", "type", {11});
    context.put_data("producer", "left" + split + "right", "schema", "type", {22});
    REQUIRE(context.checkpoint_data().size() == 2);
    auto owned = context.checkpoint_node_data({"producer"});
    REQUIRE(owned.size() == 1);
    CHECK(owned.begin()->first.endpoint.node_id.value() == "producer");
    context.erase_node_data({"producer"});
    CHECK(context.get_data("producer" + split + "left", "right", "schema", "type") ==
          RunContext::DataPayload{11});
    REQUIRE(context.restore_node_checkpoint_data({"producer"}, owned).ok());
    CHECK(context.get_data("producer", "left" + split + "right", "schema", "type") ==
          RunContext::DataPayload{22});
    const auto before = context.checkpoint_data();
    CHECK_FALSE(context.restore_node_checkpoint_data({"other"}, owned).ok());
    CHECK(context.checkpoint_data() == before);
}

TEST_CASE("Immutable payload fanout reserves bytes once and outlives its context",
          "[runtime][performance]") {
    auto budget = std::make_shared<openocean::memory::BufferBudget>(16);
    RunContext::DataView saved;
    {
        RunContext context("shared", "fanout");
        context.set_inline_budget(budget);
        context.put_data("producer", "out", "schema", "type", std::vector<std::uint8_t>(16, 7));
        const DataAddress source{
            ContextAddress::root(),
            {openocean::contracts::NodeId("producer"), openocean::contracts::PinId("out")},
            openocean::contracts::SchemaId("schema"),
            openocean::contracts::TypeId("type")};
        const DataAddress target{
            ContextAddress::root(),
            {openocean::contracts::NodeId("consumer"), openocean::contracts::PinId("in")},
            openocean::contracts::SchemaId("schema"),
            openocean::contracts::TypeId("type")};
        REQUIRE(context.share_data(source, target).ok());
        REQUIRE(context.get_data_view(source) == context.get_data_view(target));
        saved = context.get_data_view(target);
        context.erase_node_data({"producer", "consumer"});
        REQUIRE(budget->used() == 16);
        REQUIRE_THROWS(context.put_data("other", "out", "schema", "type", {1}));
    }
    REQUIRE(saved->at(0) == 7);
    saved.reset();
    REQUIRE(budget->used() == 0);
}

TEST_CASE("Payload imports reject a different run budget", "[runtime][performance][isolation]") {
    RunContext source("source", "source"), target("target", "target");
    source.put_data("n", "p", "s", "t", {1, 2});
    const DataAddress address{ContextAddress::root(),
                              {openocean::contracts::NodeId("n"), openocean::contracts::PinId("p")},
                              openocean::contracts::SchemaId("s"),
                              openocean::contracts::TypeId("t")};
    REQUIRE_FALSE(target.import_data(source, address, address).ok());
    REQUIRE_FALSE(target.has_data("n", "p", "s", "t"));
}
