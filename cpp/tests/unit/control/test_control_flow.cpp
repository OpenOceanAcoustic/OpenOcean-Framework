#include <catch2/catch_test_macros.hpp>
#include <chrono>
#include <limits>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#include "openocean/concurrency/cancellation_token.hpp"
#include "openocean/concurrency/pause_token.hpp"
#include "openocean/control/control_flow.hpp"

using namespace openocean;

namespace {

control::ControlValue text_value(std::string value) {
    return control::ControlValue::from_string(std::move(value));
}

}  // namespace

TEST_CASE("IfNode: chooses true and false branches", "[control][unit]") {
    control::IfNode node("branch_node");
    int then_calls = 0;
    int else_calls = 0;

    auto then_branch = [&] {
        ++then_calls;
        return control::ControlResult<control::ControlValue>::Ok(text_value("then"));
    };
    auto else_branch = [&] {
        ++else_calls;
        return control::ControlResult<control::ControlValue>::Ok(text_value("else"));
    };

    auto then_result = node.execute(true, then_branch, else_branch);
    REQUIRE(then_result.ok());
    REQUIRE(then_result.value().as_string() == "then");
    REQUIRE(then_calls == 1);
    REQUIRE(else_calls == 0);

    auto else_result = node.execute(false, then_branch, else_branch);
    REQUIRE(else_result.ok());
    REQUIRE(else_result.value().as_string() == "else");
    REQUIRE(then_calls == 1);
    REQUIRE(else_calls == 1);
}

TEST_CASE("ForEachNode: visits values in stable order", "[control][unit]") {
    control::ForEachNode node("scan_range");
    std::vector<std::string> visited;
    std::vector<control::ControlValue> values = {
        text_value("10m"),
        text_value("20m"),
        text_value("30m"),
    };

    auto result = node.execute(values, [&](const control::ForEachItem& item) {
        visited.push_back(item.value.as_string());
        return control::ControlResult<control::ControlValue>::Ok(
            text_value("out-" + std::to_string(item.index)));
    });

    REQUIRE(result.ok());
    REQUIRE(result.value().status == control::ControlRunStatus::kCompleted);
    REQUIRE(result.value().outputs.size() == 3);
    REQUIRE(visited == std::vector<std::string>{"10m", "20m", "30m"});
    REQUIRE(result.value().state.iterations() == 3);
    REQUIRE(result.value().state.attribute("last_value") == "30m");
}

TEST_CASE("ForEachNode: empty input completes without body call", "[control][unit][defensive]") {
    control::ForEachNode node("empty_scan");
    bool called = false;

    auto result = node.execute({}, [&](const control::ForEachItem&) {
        called = true;
        return control::ControlResult<control::ControlValue>::Ok(text_value("bad"));
    });

    REQUIRE(result.ok());
    REQUIRE_FALSE(called);
    REQUIRE(result.value().status == control::ControlRunStatus::kCompleted);
    REQUIRE(result.value().stop_reason == control::kStopReasonInputExhausted);
    REQUIRE(result.value().state.iterations() == 0);
}

TEST_CASE("ForEachNode: cancellation stops before next item", "[control][unit][defensive]") {
    concurrency::CancellationTokenSource source;
    control::ControlRunOptions options;
    options.cancellation = source.token();

    control::ForEachNode node("cancelled_scan");
    int body_calls = 0;
    std::vector<control::ControlValue> values = {
        text_value("a"),
        text_value("b"),
        text_value("c"),
    };

    auto result = node.execute(
        values,
        [&](const control::ForEachItem&) {
            ++body_calls;
            source.cancel();
            return control::ControlResult<control::ControlValue>::Ok(text_value("partial"));
        },
        options);

    REQUIRE(result.ok());
    REQUIRE(body_calls == 1);
    REQUIRE(result.value().status == control::ControlRunStatus::kCancelled);
    REQUIRE(result.value().stop_reason == control::kStopReasonCancelled);
    REQUIRE(result.value().outputs.size() == 1);
}

TEST_CASE("ForEachNode: pause stops at the next item boundary", "[control][unit][defensive]") {
    concurrency::PauseTokenSource pause_source;
    control::ControlRunOptions options;
    options.pause = pause_source.token();

    control::ForEachNode node("paused_scan");
    int body_calls = 0;
    std::vector<control::ControlValue> values = {
        text_value("a"),
        text_value("b"),
        text_value("c"),
    };

    auto result = node.execute(
        values,
        [&](const control::ForEachItem&) {
            ++body_calls;
            pause_source.request_pause("operator pause");
            return control::ControlResult<control::ControlValue>::Ok(text_value("partial"));
        },
        options);

    REQUIRE(result.ok());
    REQUIRE(body_calls == 1);
    REQUIRE(result.value().status == control::ControlRunStatus::kPaused);
    REQUIRE(result.value().stop_reason == "operator pause");
    REQUIRE(result.value().outputs.size() == 1);
    REQUIRE(result.value().state.attribute("stop_reason") == "operator pause");
}

TEST_CASE("ForEachNode: cancellation has priority over pause", "[control][unit][defensive]") {
    concurrency::CancellationTokenSource cancel_source;
    concurrency::PauseTokenSource pause_source;
    control::ControlRunOptions options;
    options.cancellation = cancel_source.token();
    options.pause = pause_source.token();

    control::ForEachNode node("cancel_over_pause");
    int body_calls = 0;

    auto result = node.execute(
        {text_value("a"), text_value("b")},
        [&](const control::ForEachItem&) {
            ++body_calls;
            pause_source.request_pause("pause loses");
            cancel_source.cancel();
            return control::ControlResult<control::ControlValue>::Ok(text_value("partial"));
        },
        options);

    REQUIRE(result.ok());
    REQUIRE(body_calls == 1);
    REQUIRE(result.value().status == control::ControlRunStatus::kCancelled);
    REQUIRE(result.value().stop_reason == control::kStopReasonCancelled);
}

TEST_CASE("WhileNode: runs until predicate stops", "[control][unit]") {
    control::WhileNode node("while_converge");
    control::ControlRunOptions options;
    options.max_iterations = 8;
    int predicate_calls = 0;

    auto result = node.execute(
        [&](const control::IterationState&) {
            return control::ControlResult<bool>::Ok(predicate_calls++ < 3);
        },
        [&](control::IterationState& state) {
            state.set_attribute("last_iteration", std::to_string(state.iterations()));
            return Status::Ok();
        },
        options);

    REQUIRE(result.ok());
    REQUIRE(result.value().status == control::ControlRunStatus::kCompleted);
    REQUIRE(result.value().stop_reason == control::kStopReasonPredicateFalse);
    REQUIRE(result.value().state.iterations() == 3);
    REQUIRE(result.value().state.attribute("last_iteration") == "2");
}

TEST_CASE("WhileNode: pause stops at the next iteration boundary", "[control][unit][defensive]") {
    concurrency::PauseTokenSource pause_source;
    control::WhileNode node("while_pause");
    control::ControlRunOptions options;
    options.max_iterations = 8;
    options.pause = pause_source.token();

    auto result = node.execute(
        [](const control::IterationState&) { return control::ControlResult<bool>::Ok(true); },
        [&](control::IterationState&) {
            pause_source.request_pause("pause after iteration");
            return Status::Ok();
        },
        options);

    REQUIRE(result.ok());
    REQUIRE(result.value().status == control::ControlRunStatus::kPaused);
    REQUIRE(result.value().stop_reason == "pause after iteration");
    REQUIRE(result.value().state.iterations() == 1);
}

TEST_CASE("WhileNode: max iteration guard prevents infinite loops", "[control][unit][defensive]") {
    control::WhileNode node("guarded_loop");
    control::ControlRunOptions options;
    options.max_iterations = 2;
    int body_calls = 0;

    auto result = node.execute(
        [](const control::IterationState&) { return control::ControlResult<bool>::Ok(true); },
        [&](control::IterationState&) {
            ++body_calls;
            return Status::Ok();
        },
        options);

    REQUIRE(result.ok());
    REQUIRE(body_calls == 2);
    REQUIRE(result.value().status == control::ControlRunStatus::kStopped);
    REQUIRE(result.value().stop_reason == control::kStopReasonMaxIterations);
    REQUIRE(result.value().state.iterations() == 2);
}

TEST_CASE("WhileNode: body failure propagates diagnostic status", "[control][unit][defensive]") {
    control::WhileNode node("failing_loop");
    control::ControlRunOptions options;
    options.max_iterations = 4;

    auto result = node.execute(
        [](const control::IterationState&) { return control::ControlResult<bool>::Ok(true); },
        [](control::IterationState&) {
            return Status::Error(ErrorCode::kRuntimeError, "model diverged");
        },
        options);

    REQUIRE(result.is_error());
    REQUIRE(result.status().code() == ErrorCode::kRuntimeError);
    REQUIRE(result.status().node_id() == "failing_loop");
    REQUIRE(result.status().field_path() == "body");
}

TEST_CASE("StopCondition: max elapsed stops long running loop", "[control][unit][defensive]") {
    control::WhileNode node("timed_loop");
    control::ControlRunOptions options;
    options.max_iterations = 1000;
    options.max_elapsed = std::chrono::milliseconds(1);

    auto result = node.execute(
        [](const control::IterationState&) { return control::ControlResult<bool>::Ok(true); },
        [](control::IterationState&) {
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
            return Status::Ok();
        },
        options);

    REQUIRE(result.ok());
    REQUIRE(result.value().status == control::ControlRunStatus::kStopped);
    REQUIRE(result.value().stop_reason == control::kStopReasonMaxElapsed);
    REQUIRE(result.value().state.iterations() >= 1);
}

TEST_CASE("SubWorkflowNode: returns outputs and records provenance", "[control][unit][smoke]") {
    control::SubWorkflowNode node("subgraph_node", "wf-parameter-sweep");
    control::ControlMap inputs;
    inputs["range"] = control::ControlValue::from_int64(1200);

    auto result = node.execute(
        inputs, [](const control::ControlMap& received, control::IterationState& state) {
            state.set_attribute("model", "mock-compute");
            control::ControlMap outputs;
            outputs["tl"] = control::ControlValue::from_double(61.5);
            outputs["range_echo"] = received.at("range");
            return control::ControlResult<control::ControlMap>::Ok(std::move(outputs));
        });

    REQUIRE(result.ok());
    REQUIRE(result.value().workflow_id == "wf-parameter-sweep");
    REQUIRE(result.value().outputs.at("tl").as_double() == 61.5);
    REQUIRE(result.value().outputs.at("range_echo").as_int64() == 1200);
    REQUIRE(result.value().state.attribute("workflow_id") == "wf-parameter-sweep");
    REQUIRE(result.value().state.attribute("model") == "mock-compute");
}

TEST_CASE("SubWorkflowNode: failure carries workflow context", "[control][unit][defensive]") {
    control::SubWorkflowNode node("bad_subgraph", "wf-inversion");
    control::ControlMap inputs;

    auto result = node.execute(inputs, [](const control::ControlMap&, control::IterationState&) {
        return control::ControlResult<control::ControlMap>::Error(ErrorCode::kInvalidArgument,
                                                                  "missing observed signal");
    });

    REQUIRE(result.is_error());
    REQUIRE(result.status().code() == ErrorCode::kInvalidArgument);
    REQUIRE(result.status().node_id() == "bad_subgraph");
    REQUIRE(result.status().field_path() == "subworkflow:wf-inversion");
}

TEST_CASE("ControlValue: maps round trip through JSON preserving scalar types",
          "[control][unit][roundtrip]") {
    control::ControlMap values;
    values["enabled"] = control::ControlValue::from_bool(true);
    values["count"] = control::ControlValue::from_int64(3);
    values["threshold"] = control::ControlValue::from_double(0.75);
    values["mode"] = text_value("scan");

    auto encoded = control::control_map_to_json(values);
    auto decoded = control::control_map_from_json(encoded);

    REQUIRE(decoded.ok());
    REQUIRE(decoded.value().at("enabled").as_bool());
    REQUIRE(decoded.value().at("count").as_int64() == 3);
    REQUIRE(decoded.value().at("threshold").as_double() == 0.75);
    REQUIRE(decoded.value().at("mode").as_string() == "scan");
}

TEST_CASE("ControlValue: scalar conversions and JSON rejection are defensive",
          "[control][unit][defensive]") {
    auto null_value = control::ControlValue::null();
    REQUIRE(null_value.kind() == control::ControlValueKind::kNull);
    REQUIRE(null_value.is_null());
    REQUIRE(null_value.describe() == "null");
    REQUIRE_FALSE(null_value.as_bool());
    REQUIRE(null_value.as_int64() == 0);
    REQUIRE(null_value.as_double() == 0.0);
    REQUIRE(null_value.as_string().empty());

    REQUIRE(control::ControlValue::from_bool(true).as_int64() == 1);
    REQUIRE(control::ControlValue::from_bool(true).as_double() == 1.0);
    REQUIRE(control::ControlValue::from_int64(7).as_double() == 7.0);
    REQUIRE(control::ControlValue::from_double(3.75).as_int64() == 3);
    REQUIRE(control::ControlValue::from_double(1.5).describe().find("1.5") != std::string::npos);

    REQUIRE(control::control_value_to_json(null_value).is_null());
    REQUIRE(control::control_value_from_json(nlohmann::json::array()).is_error());
    REQUIRE(control::control_map_from_json(nlohmann::json::array()).is_error());
    REQUIRE(control::control_map_from_json(nlohmann::json{{"", 1}}).is_error());
    REQUIRE(control::control_map_from_json(nlohmann::json{{"bad", nlohmann::json::array()}})
                .is_error());
}

TEST_CASE("IfNode: validates ids, handlers, and child failures", "[control][unit][defensive]") {
    control::IfNode missing_id("");
    auto ok_branch = [] {
        return control::ControlResult<control::ControlValue>::Ok(text_value("ok"));
    };
    REQUIRE(missing_id.execute(true, ok_branch, ok_branch).is_error());

    control::IfNode node("if_defensive");
    REQUIRE(node.execute(true, {}, ok_branch).is_error());
    REQUIRE(node.execute(false, ok_branch, {}).is_error());

    auto failed_branch = [] {
        return control::ControlResult<control::ControlValue>::Error(ErrorCode::kRuntimeError,
                                                                    "branch failed");
    };
    auto result = node.execute(true, failed_branch, ok_branch);
    REQUIRE(result.is_error());
    REQUIRE(result.status().node_id() == "if_defensive");
    REQUIRE(result.status().field_path() == "then_branch");
}

TEST_CASE("ForEachNode: validates guards and propagates body failures",
          "[control][unit][defensive]") {
    control::ForEachNode missing_id("");
    REQUIRE(missing_id
                .execute({text_value("x")},
                         [](const control::ForEachItem&) {
                             return control::ControlResult<control::ControlValue>::Ok(
                                 text_value("unused"));
                         })
                .is_error());

    control::ForEachNode node("foreach_defensive");
    REQUIRE(node.execute({text_value("x")}, {}).is_error());

    control::ControlRunOptions zero_iterations;
    zero_iterations.max_iterations = 0;
    REQUIRE(node.execute(
                    {text_value("x")},
                    [](const control::ForEachItem&) {
                        return control::ControlResult<control::ControlValue>::Ok(
                            text_value("unused"));
                    },
                    zero_iterations)
                .is_error());

    control::ControlRunOptions bad_elapsed;
    bad_elapsed.max_elapsed = std::chrono::milliseconds{0};
    REQUIRE(node.execute(
                    {text_value("x")},
                    [](const control::ForEachItem&) {
                        return control::ControlResult<control::ControlValue>::Ok(
                            text_value("unused"));
                    },
                    bad_elapsed)
                .is_error());

    auto failed = node.execute({text_value("x")}, [](const control::ForEachItem&) {
        return control::ControlResult<control::ControlValue>::Error(ErrorCode::kRuntimeError,
                                                                    "body failed");
    });
    REQUIRE(failed.is_error());
    REQUIRE(failed.status().node_id() == "foreach_defensive");
    REQUIRE(failed.status().field_path() == "body");
}

TEST_CASE("WhileNode: validates handlers, cancellation, and predicate failures",
          "[control][unit][defensive]") {
    control::WhileNode missing_id("");
    REQUIRE(missing_id
                .execute(
                    [](const control::IterationState&) {
                        return control::ControlResult<bool>::Ok(false);
                    },
                    [](control::IterationState&) { return Status::Ok(); })
                .is_error());

    control::WhileNode node("while_defensive");
    REQUIRE(node.execute({}, [](control::IterationState&) { return Status::Ok(); }).is_error());
    REQUIRE(node.execute(
                    [](const control::IterationState&) {
                        return control::ControlResult<bool>::Ok(false);
                    },
                    {})
                .is_error());

    concurrency::CancellationTokenSource cancel_source;
    cancel_source.cancel();
    control::ControlRunOptions cancelled;
    cancelled.cancellation = cancel_source.token();
    auto cancelled_result = node.execute(
        [](const control::IterationState&) { return control::ControlResult<bool>::Ok(true); },
        [](control::IterationState&) { return Status::Ok(); }, cancelled);
    REQUIRE(cancelled_result.ok());
    REQUIRE(cancelled_result.value().status == control::ControlRunStatus::kCancelled);

    auto predicate_failure = node.execute(
        [](const control::IterationState&) {
            return control::ControlResult<bool>::Error(ErrorCode::kRuntimeError,
                                                       "predicate failed");
        },
        [](control::IterationState&) { return Status::Ok(); });
    REQUIRE(predicate_failure.is_error());
    REQUIRE(predicate_failure.status().field_path() == "predicate");
}

TEST_CASE("SubWorkflowNode: validates node id, workflow id, and handler presence",
          "[control][unit][defensive]") {
    control::ControlMap inputs;
    control::SubWorkflowNode missing_node("", "wf");
    REQUIRE(missing_node
                .execute(inputs,
                         [](const control::ControlMap&, control::IterationState&) {
                             return control::ControlResult<control::ControlMap>::Ok(
                                 control::ControlMap{});
                         })
                .is_error());

    control::SubWorkflowNode missing_workflow("sub", "");
    REQUIRE(missing_workflow
                .execute(inputs,
                         [](const control::ControlMap&, control::IterationState&) {
                             return control::ControlResult<control::ControlMap>::Ok(
                                 control::ControlMap{});
                         })
                .is_error());

    control::SubWorkflowNode missing_handler("sub", "wf");
    REQUIRE(missing_handler.execute(inputs, {}).is_error());
}

TEST_CASE("ControlValue rejects nonrepresentable integer conversion", "[control][defensive]") {
    for (const auto value :
         {9223372036854775808.0, -18446744073709551616.0, std::numeric_limits<double>::infinity(),
          std::numeric_limits<double>::quiet_NaN()})
        REQUIRE_THROWS_AS(control::ControlValue::from_double(value).as_int64(), std::out_of_range);
    REQUIRE(control::ControlValue::from_double(3.5).as_int64() == 3);
    REQUIRE(control::ControlValue::from_double(-9223372036854775808.0).as_int64() ==
            std::numeric_limits<std::int64_t>::min());
}
