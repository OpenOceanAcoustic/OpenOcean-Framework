#include <catch2/catch_test_macros.hpp>

#include "openocean/debug/watch_capture.hpp"
#include "openocean/runtime/run_context.hpp"

namespace {
using namespace openocean;

compiler::PlanNode watched_node() {
    compiler::PlanNode node;
    node.node_id = "node";
    node.manifest_node_id = "test.node";
    compiler::PlanPinContract input;
    input.pin_id = "input";
    input.schema_id = "json.v1";
    input.type_id = "json";
    node.inputs.push_back(input);
    return node;
}
}  // namespace

TEST_CASE("debug watch captures bounded JSON field previews", "[debug][watch]") {
    debug::DebugSessionConfig config;
    config.debug_session_id = "watch";
    config.run_id = "run";
    config.max_watch_preview_bytes = 4;
    debug::DebugWatch watch;
    watch.watch_id = "frequency";
    watch.kind = debug::DebugWatchKind::kNodeInput;
    watch.node_id = "node";
    watch.pin_id = "input";
    watch.field_path = "config.frequency";
    config.watches.push_back(watch);
    auto controller = debug::DebugController::create(config);
    REQUIRE(controller.ok());
    runtime::RunContext context("run", "watch");
    const auto text = std::string{"{\"config\":{\"frequency\":12345}}"};
    context.put_data("node", "input", "json.v1", "json", {text.begin(), text.end()});
    const auto status = debug::capture_node_watches(
        watched_node(), debug::DebugBoundaryKind::kBeforeNode, context, *controller.value());
    REQUIRE(status.ok());
    const auto values = controller.value()->watch_values();
    REQUIRE(values.size() == 1);
    CHECK(values.front().bytes == 5);
    CHECK(values.front().preview == "1234");
    CHECK(values.front().truncated);
    CHECK_FALSE(values.front().digest.empty());
}

TEST_CASE("debug watch rejects traversal through non-object JSON", "[debug][watch][defensive]") {
    debug::DebugSessionConfig config;
    config.debug_session_id = "watch-bad";
    config.run_id = "run-bad";
    debug::DebugWatch watch;
    watch.watch_id = "bad";
    watch.kind = debug::DebugWatchKind::kNodeInput;
    watch.node_id = "node";
    watch.pin_id = "input";
    watch.field_path = "config.frequency";
    config.watches.push_back(watch);
    auto controller = debug::DebugController::create(config);
    REQUIRE(controller.ok());
    runtime::RunContext context("run-bad", "watch");
    const auto text = std::string{"{\"config\":4}"};
    context.put_data("node", "input", "json.v1", "json", {text.begin(), text.end()});
    CHECK_FALSE(debug::capture_node_watches(watched_node(), debug::DebugBoundaryKind::kBeforeNode,
                                            context, *controller.value())
                    .ok());
}

TEST_CASE("debug watch rejects malformed JSON and unknown pins", "[debug][watch][defensive]") {
    debug::DebugSessionConfig config;
    config.debug_session_id = "watch-errors";
    config.run_id = "run-errors";
    debug::DebugWatch watch;
    watch.watch_id = "bad";
    watch.kind = debug::DebugWatchKind::kNodeInput;
    watch.node_id = "node";
    watch.pin_id = "missing";
    config.watches = {watch};
    auto controller = debug::DebugController::create(config);
    REQUIRE(controller.ok());
    runtime::RunContext context("run-errors", "watch");
    CHECK_FALSE(debug::capture_node_watches(watched_node(), debug::DebugBoundaryKind::kBeforeNode,
                                            context, *controller.value())
                    .ok());
    watch.pin_id = "input";
    watch.field_path = "value";
    config.watches = {watch};
    controller = debug::DebugController::create(config);
    REQUIRE(controller.ok());
    const std::string malformed = "not-json";
    context.put_data("node", "input", "json.v1", "json", {malformed.begin(), malformed.end()});
    CHECK_FALSE(debug::capture_node_watches(watched_node(), debug::DebugBoundaryKind::kBeforeNode,
                                            context, *controller.value())
                    .ok());
}

TEST_CASE("debug output watch marks artifact descriptors without expanding them",
          "[debug][watch][artifact]") {
    auto node = watched_node();
    node.inputs.clear();
    compiler::PlanPinContract output;
    output.pin_id = "artifact";
    output.schema_id = "artifact.v1";
    output.type_id = "artifact_descriptor";
    node.outputs.push_back(output);
    debug::DebugSessionConfig config;
    config.debug_session_id = "artifact";
    config.run_id = "run-artifact";
    debug::DebugWatch watch;
    watch.watch_id = "artifact";
    watch.kind = debug::DebugWatchKind::kNodeOutput;
    watch.node_id = "node";
    watch.pin_id = "artifact";
    config.watches = {watch};
    auto controller = debug::DebugController::create(config);
    REQUIRE(controller.ok());
    runtime::RunContext context("run-artifact", "watch");
    const std::string descriptor = "descriptor";
    context.put_data("node", "artifact", "artifact.v1", "artifact_descriptor",
                     {descriptor.begin(), descriptor.end()});
    REQUIRE(debug::capture_node_watches(node, debug::DebugBoundaryKind::kAfterNode, context,
                                        *controller.value())
                .ok());
    REQUIRE(controller.value()->watch_values().size() == 1);
    CHECK(controller.value()->watch_values().front().attributes.at("representation") ==
          "artifact_descriptor");
}

TEST_CASE("debug event watch captures a bounded payload at the declared interface method",
          "[debug][watch][event]") {
    debug::DebugSessionConfig config;
    config.debug_session_id = "watch-event";
    config.run_id = "run-event";
    config.max_watch_preview_bytes = 3;
    debug::DebugWatch watch;
    watch.watch_id = "event-value";
    watch.kind = debug::DebugWatchKind::kEventPayload;
    watch.interface_asset_id = "interface.asset";
    watch.method_id = "on_sample";
    watch.field_path = "sample.value";
    config.watches = {watch};
    auto controller = debug::DebugController::create(config);
    REQUIRE(controller.ok());

    const std::string json = R"({"sample":{"value":12345}})";
    runtime::RunContext::DataPayload payload(json.begin(), json.end());
    REQUIRE(
        debug::capture_event_watches("interface.asset", "on_sample", payload, *controller.value())
            .ok());
    const auto values = controller.value()->watch_values();
    REQUIRE(values.size() == 1);
    CHECK(values.front().bytes == 5);
    CHECK(values.front().preview == "123");
    CHECK(values.front().truncated);
    CHECK(values.front().attributes.at("representation") == "event_payload");

    REQUIRE(debug::capture_event_watches("other.asset", "on_sample", payload, *controller.value())
                .ok());
    CHECK(controller.value()->watch_values().empty());
}

TEST_CASE("debug event watch rejects incomplete identity and invalid field paths",
          "[debug][watch][event][defensive]") {
    debug::DebugSessionConfig config;
    config.debug_session_id = "watch-event-bad";
    config.run_id = "run-event-bad";
    debug::DebugWatch watch;
    watch.watch_id = "event-value";
    watch.kind = debug::DebugWatchKind::kEventPayload;
    config.watches = {watch};
    REQUIRE_FALSE(debug::DebugController::create(config).ok());

    watch.interface_asset_id = "interface.asset";
    watch.method_id = "on_sample";
    watch.field_path = "missing.value";
    config.watches = {watch};
    auto controller = debug::DebugController::create(config);
    REQUIRE(controller.ok());
    const std::string json = R"({"sample":{"value":1}})";
    runtime::RunContext::DataPayload payload(json.begin(), json.end());
    REQUIRE_FALSE(
        debug::capture_event_watches("interface.asset", "on_sample", payload, *controller.value())
            .ok());
}
