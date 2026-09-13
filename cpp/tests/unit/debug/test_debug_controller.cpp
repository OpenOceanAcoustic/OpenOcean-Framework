#include <atomic>
#include <catch2/catch_test_macros.hpp>
#include <chrono>
#include <thread>

#include "openocean/debug/debug_controller.hpp"

using namespace std::chrono_literals;

namespace {
using namespace openocean;

debug::DebugBreakpoint before(std::string id, std::string node) {
    debug::DebugBreakpoint value;
    value.breakpoint_id = std::move(id);
    value.kind = debug::DebugBreakpointKind::kBeforeNode;
    value.node_id = std::move(node);
    return value;
}

debug::DebugBoundary node_boundary(debug::DebugBoundaryKind kind, std::string node,
                                   std::string asset = {}, std::string call_site = {}) {
    debug::DebugBoundary value;
    value.kind = kind;
    value.node_id = std::move(node);
    value.asset_id = std::move(asset);
    value.call_site_path = std::move(call_site);
    return value;
}
}  // namespace

TEST_CASE("debug controller validates run-scoped breakpoint identity and budgets",
          "[debug][contract][defensive]") {
    debug::DebugSessionConfig config;
    config.debug_session_id = "debug-1";
    config.run_id = "run-1";
    config.max_breakpoints = 1;
    config.breakpoints = {before("bp", "node-a"), before("bp", "node-b")};
    const auto duplicate = debug::DebugController::create(config);
    REQUIRE_FALSE(duplicate.ok());

    config.breakpoints = {before("bp-a", "node-a"), before("bp-b", "node-b")};
    const auto over_budget = debug::DebugController::create(config);
    REQUIRE_FALSE(over_budget.ok());
}

TEST_CASE("debug breakpoint blocks until continue and does not immediately re-hit",
          "[debug][runtime]") {
    debug::DebugSessionConfig config;
    config.debug_session_id = "debug-continue";
    config.run_id = "run-continue";
    config.breakpoints = {before("bp", "node-a")};
    auto created = debug::DebugController::create(config);
    REQUIRE(created.ok());
    auto controller = created.value();
    REQUIRE(controller->start().ok());

    std::atomic<bool> crossed{false};
    std::jthread worker([&] {
        const auto status =
            controller->on_boundary(node_boundary(debug::DebugBoundaryKind::kBeforeNode, "node-a"));
        REQUIRE(status.ok());
        crossed.store(true);
    });

    for (int i = 0; i < 100 && controller->status().state != debug::DebugSessionState::kPaused;
         ++i) {
        std::this_thread::sleep_for(1ms);
    }
    CHECK(controller->status().state == debug::DebugSessionState::kPaused);
    CHECK(controller->status().breakpoint_id == "bp");
    CHECK_FALSE(crossed.load());
    REQUIRE(controller->continue_execution().ok());
    worker.join();
    CHECK(crossed.load());

    std::jthread second([&] {
        CHECK(
            controller->on_boundary(node_boundary(debug::DebugBoundaryKind::kBeforeNode, "node-a"))
                .ok());
    });
    second.join();
    CHECK(controller->status().state == debug::DebugSessionState::kRunning);

    CHECK(controller->on_boundary(node_boundary(debug::DebugBoundaryKind::kAfterNode, "node-a"))
              .ok());
    std::atomic<bool> canceled_boundary{false};
    std::jthread third([&] {
        const auto status =
            controller->on_boundary(node_boundary(debug::DebugBoundaryKind::kBeforeNode, "node-a"));
        canceled_boundary.store(status.code() == ErrorCode::kCancelled);
    });
    for (int i = 0; i < 100 && controller->status().state != debug::DebugSessionState::kPaused;
         ++i) {
        std::this_thread::sleep_for(1ms);
    }
    CHECK(controller->status().state == debug::DebugSessionState::kPaused);
    REQUIRE(controller->cancel().ok());
    third.join();
    CHECK(canceled_boundary.load());
}

TEST_CASE("debug step over pauses after the current node", "[debug][step]") {
    debug::DebugSessionConfig config;
    config.debug_session_id = "debug-step-over";
    config.run_id = "run-step-over";
    config.breakpoints = {before("bp", "node")};
    auto created = debug::DebugController::create(config);
    REQUIRE(created.ok());
    auto controller = created.value();
    REQUIRE(controller->start().ok());
    std::jthread first([&] {
        (void)controller->on_boundary(node_boundary(debug::DebugBoundaryKind::kBeforeNode, "node"));
    });
    for (int i = 0; i < 100 && controller->status().state != debug::DebugSessionState::kPaused; ++i)
        std::this_thread::sleep_for(1ms);
    REQUIRE(controller->step_over().ok());
    first.join();
    std::jthread after([&] {
        (void)controller->on_boundary(node_boundary(debug::DebugBoundaryKind::kAfterNode, "node"));
    });
    for (int i = 0; i < 100 && controller->status().state != debug::DebugSessionState::kPaused; ++i)
        std::this_thread::sleep_for(1ms);
    CHECK(controller->status().pause_reason == debug::DebugPauseReason::kStepComplete);
    REQUIRE(controller->cancel().ok());
    after.join();
}

TEST_CASE("debug step over ignores same-named nodes in nested call frames",
          "[debug][step][call-frame]") {
    debug::DebugSessionConfig config;
    config.debug_session_id = "debug-frame-safe-step-over";
    config.run_id = "run-frame-safe-step-over";
    config.breakpoints = {before("bp", "call")};
    auto created = debug::DebugController::create(config);
    REQUIRE(created.ok());
    auto controller = created.value();
    REQUIRE(controller->start().ok());

    std::jthread origin([&] {
        (void)controller->on_boundary(
            node_boundary(debug::DebugBoundaryKind::kBeforeNode, "call", "root", "root"));
    });
    for (int i = 0; i < 100 && controller->status().state != debug::DebugSessionState::kPaused;
         ++i) {
        std::this_thread::sleep_for(1ms);
    }
    REQUIRE(controller->step_over().ok());
    origin.join();

    CHECK(controller
              ->on_boundary(
                  node_boundary(debug::DebugBoundaryKind::kAfterNode, "call", "child", "root/call"))
              .ok());
    CHECK(controller->status().state == debug::DebugSessionState::kRunning);

    std::jthread parent_after([&] {
        (void)controller->on_boundary(
            node_boundary(debug::DebugBoundaryKind::kAfterNode, "call", "root", "root"));
    });
    for (int i = 0; i < 100 && controller->status().state != debug::DebugSessionState::kPaused;
         ++i) {
        std::this_thread::sleep_for(1ms);
    }
    CHECK(controller->status().boundary.asset_id == "root");
    CHECK(controller->status().boundary.call_site_path == "root");
    REQUIRE(controller->cancel().ok());
    parent_after.join();
}

TEST_CASE(
    "debug step into pauses at the child callable first node and step event pauses after "
    "activation",
    "[debug][step][simulation]") {
    debug::DebugSessionConfig config;
    config.debug_session_id = "debug-step-into";
    config.run_id = "run-step-into";
    config.breakpoints = {before("bp", "call")};
    auto created = debug::DebugController::create(config);
    REQUIRE(created.ok());
    auto controller = created.value();
    REQUIRE(controller->start().ok());
    std::jthread first([&] {
        (void)controller->on_boundary(node_boundary(debug::DebugBoundaryKind::kBeforeNode, "call"));
    });
    for (int i = 0; i < 100 && controller->status().state != debug::DebugSessionState::kPaused; ++i)
        std::this_thread::sleep_for(1ms);
    REQUIRE(controller->step_into().ok());
    first.join();
    debug::DebugBoundary enter;
    enter.kind = debug::DebugBoundaryKind::kCallableEnter;
    enter.asset_id = "child";
    enter.call_site_path = "root/call";
    REQUIRE(controller->on_boundary(enter).ok());
    CHECK(controller->status().state == debug::DebugSessionState::kRunning);
    std::jthread child([&] {
        (void)controller->on_boundary(
            node_boundary(debug::DebugBoundaryKind::kBeforeNode, "entry", "child", "root/call"));
    });
    for (int i = 0; i < 100 && controller->status().state != debug::DebugSessionState::kPaused; ++i)
        std::this_thread::sleep_for(1ms);
    CHECK(controller->status().boundary.kind == debug::DebugBoundaryKind::kBeforeNode);
    CHECK(controller->status().boundary.node_id == "entry");
    REQUIRE(controller->step_event().ok());
    child.join();
    debug::DebugBoundary event;
    event.kind = debug::DebugBoundaryKind::kAfterEvent;
    std::jthread event_thread([&] { (void)controller->on_boundary(event); });
    for (int i = 0; i < 100 && controller->status().state != debug::DebugSessionState::kPaused; ++i)
        std::this_thread::sleep_for(1ms);
    CHECK(controller->status().boundary.kind == debug::DebugBoundaryKind::kAfterEvent);
    REQUIRE(controller->cancel().ok());
    event_thread.join();
}

TEST_CASE("debug watches are bounded and unavailable for mutation while running",
          "[debug][watch][defensive]") {
    debug::DebugSessionConfig config;
    config.debug_session_id = "debug-watch";
    config.run_id = "run-watch";
    config.max_watches = 1;
    debug::DebugWatch first;
    first.watch_id = "first";
    first.node_id = "node";
    first.pin_id = "in";
    debug::DebugWatch second = first;
    second.watch_id = "second";
    auto created = debug::DebugController::create(config);
    REQUIRE(created.ok());
    CHECK_FALSE(created.value()->set_watches({first, second}).ok());
    REQUIRE(created.value()->set_watches({first}).ok());
    REQUIRE(created.value()->start().ok());
    CHECK_FALSE(created.value()->set_watches({second}).ok());
}

TEST_CASE("debug contracts reject malformed identities and expose stable enum text",
          "[debug][contract][defensive]") {
    CHECK(debug::to_string(debug::DebugBreakpointKind::kAfterNode) == "after_node");
    CHECK(debug::to_string(debug::DebugBreakpointKind::kEvent) == "event");
    CHECK(debug::to_string(debug::DebugBoundaryKind::kStateRollback) == "state_rollback");
    CHECK(debug::to_string(debug::DebugSessionState::kFailed) == "failed");
    CHECK(debug::to_string(debug::DebugPauseReason::kDiagnosticFailure) == "diagnostic_failure");
    CHECK(debug::to_string(debug::DebugStepMode::kStepEvent) == "step_event");
    CHECK(debug::to_string(debug::DebugWatchKind::kEventPayload) == "event_payload");

    debug::DebugSessionConfig config;
    config.debug_session_id = "bad";
    config.run_id = "run";
    debug::DebugBreakpoint malformed;
    malformed.kind = debug::DebugBreakpointKind::kBeforeNode;
    config.breakpoints = {malformed};
    CHECK_FALSE(debug::DebugController::create(config).ok());
    malformed.breakpoint_id = "event";
    malformed.kind = debug::DebugBreakpointKind::kEvent;
    config.breakpoints = {malformed};
    CHECK_FALSE(debug::DebugController::create(config).ok());
    malformed.kind = debug::DebugBreakpointKind::kBeforeNode;
    config.breakpoints = {malformed};
    CHECK_FALSE(debug::DebugController::create(config).ok());
    config.breakpoints.clear();
    debug::DebugWatch watch;
    watch.watch_id = std::string("bad\0id", 6);
    config.watches = {watch};
    CHECK_FALSE(debug::DebugController::create(config).ok());
    watch.watch_id = "watch";
    watch.field_path = std::string("bad\0path", 8);
    config.watches = {watch};
    CHECK_FALSE(debug::DebugController::create(config).ok());
    config.watches.clear();
    config.max_watch_preview_bytes = 0;
    CHECK_FALSE(debug::DebugController::create(config).ok());
    config.debug_session_id.clear();
    config.max_watch_preview_bytes = 1;
    CHECK_FALSE(debug::DebugController::create(config).ok());
}

TEST_CASE("debug pause timeout cancels the blocked boundary and protects terminal state",
          "[debug][timeout][defensive]") {
    debug::DebugSessionConfig config;
    config.debug_session_id = "timeout";
    config.run_id = "run-timeout";
    config.pause_timeout = std::chrono::milliseconds(5);
    config.breakpoints = {before("bp", "node")};
    auto created = debug::DebugController::create(config);
    REQUIRE(created.ok());
    REQUIRE(created.value()->start().ok());
    CHECK_FALSE(created.value()->start().ok());
    const auto status =
        created.value()->on_boundary(node_boundary(debug::DebugBoundaryKind::kBeforeNode, "node"));
    CHECK(status.code() == ErrorCode::kCancelled);
    CHECK(created.value()->status().state == debug::DebugSessionState::kCanceled);
    CHECK(created.value()
              ->on_boundary(node_boundary(debug::DebugBoundaryKind::kAfterNode, "node"))
              .code() == ErrorCode::kCancelled);
    created.value()->complete(false, "preserve canceled");
    CHECK(created.value()->status().state == debug::DebugSessionState::kCanceled);
}
