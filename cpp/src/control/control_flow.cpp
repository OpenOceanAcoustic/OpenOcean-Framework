#include "openocean/control/control_flow.hpp"

#include <nlohmann/json.hpp>

#include <cmath>
#include <limits>
#include <stdexcept>
#include <sstream>
#include <utility>

namespace openocean::control {
namespace {

[[nodiscard]] Status control_error(ErrorCode code,
                                   std::string message,
                                   std::string node_id,
                                   std::string field_path,
                                   std::string suggestion = {}) noexcept {
    return Status::Error(code,
                         std::move(message),
                         "control",
                         std::move(node_id),
                         {},
                         std::move(field_path),
                         std::move(suggestion));
}

[[nodiscard]] Status validate_node_id(const std::string& node_id) noexcept {
    if (!node_id.empty()) return Status::Ok();
    return control_error(ErrorCode::kInvalidArgument,
                         "control node id must not be empty",
                         {},
                         "node_id",
                         "Pass a stable Blueprint node id.");
}

[[nodiscard]] Status validate_handler(bool present,
                                      const std::string& node_id,
                                      std::string field_path) noexcept {
    if (present) return Status::Ok();
    return control_error(ErrorCode::kInvalidArgument,
                         "control handler must not be empty",
                         node_id,
                         std::move(field_path),
                         "Install a callable before executing the control node.");
}

[[nodiscard]] Status wrap_child_status(const Status& status,
                                       const std::string& node_id,
                                       std::string field_path) noexcept {
    if (status.ok()) return Status::Ok();
    return Status::Error(status.code(),
                         status.message(),
                         "control",
                         node_id,
                         status.pin_id(),
                         std::move(field_path),
                         status.suggestion());
}

}  // namespace

ControlValue::ControlValue(Storage value) noexcept : value_(std::move(value)) {}

ControlValue ControlValue::null() noexcept {
    return ControlValue(Storage{std::monostate{}});
}

ControlValue ControlValue::from_bool(bool value) noexcept {
    return ControlValue(Storage{value});
}

ControlValue ControlValue::from_int64(std::int64_t value) noexcept {
    return ControlValue(Storage{value});
}

ControlValue ControlValue::from_double(double value) noexcept {
    return ControlValue(Storage{value});
}

ControlValue ControlValue::from_string(std::string value) noexcept {
    return ControlValue(Storage{std::move(value)});
}

ControlValueKind ControlValue::kind() const noexcept {
    switch (value_.index()) {
        case 0: return ControlValueKind::kNull;
        case 1: return ControlValueKind::kBool;
        case 2: return ControlValueKind::kInt64;
        case 3: return ControlValueKind::kDouble;
        default: return ControlValueKind::kString;
    }
}

bool ControlValue::is_null() const noexcept {
    return std::holds_alternative<std::monostate>(value_);
}

bool ControlValue::as_bool() const noexcept {
    const auto* value = std::get_if<bool>(&value_);
    return value != nullptr && *value;
}

std::int64_t ControlValue::as_int64() const {
    if (const auto* value = std::get_if<std::int64_t>(&value_)) return *value;
    if (const auto* value = std::get_if<bool>(&value_)) return *value ? 1 : 0;
    if (const auto* value = std::get_if<double>(&value_)) {
        // The positive limit is exclusive: double(INT64_MAX) rounds to 2^63.
        constexpr double upper = 9223372036854775808.0;
        if (!std::isfinite(*value) || *value < -upper || *value >= upper)
            throw std::out_of_range("control value cannot be represented as int64");
        return static_cast<std::int64_t>(*value);
    }
    return 0;
}

double ControlValue::as_double() const noexcept {
    if (const auto* value = std::get_if<double>(&value_)) return *value;
    if (const auto* value = std::get_if<std::int64_t>(&value_)) return static_cast<double>(*value);
    if (const auto* value = std::get_if<bool>(&value_)) return *value ? 1.0 : 0.0;
    return 0.0;
}

const std::string& ControlValue::as_string() const noexcept {
    static const std::string kEmpty;
    if (const auto* value = std::get_if<std::string>(&value_)) return *value;
    return kEmpty;
}

std::string ControlValue::describe() const {
    switch (kind()) {
        case ControlValueKind::kNull: return "null";
        case ControlValueKind::kBool: return as_bool() ? "true" : "false";
        case ControlValueKind::kInt64: return std::to_string(as_int64());
        case ControlValueKind::kDouble: {
            std::ostringstream out;
            out << as_double();
            return out.str();
        }
        case ControlValueKind::kString: return as_string();
    }
    return {};
}

nlohmann::json control_value_to_json(const ControlValue& value) {
    switch (value.kind()) {
        case ControlValueKind::kNull: return nullptr;
        case ControlValueKind::kBool: return value.as_bool();
        case ControlValueKind::kInt64: return value.as_int64();
        case ControlValueKind::kDouble: return value.as_double();
        case ControlValueKind::kString: return value.as_string();
    }
    return nullptr;
}

ControlResult<ControlValue> control_value_from_json(const nlohmann::json& json) {
    if (json.is_null()) return ControlResult<ControlValue>::Ok(ControlValue::null());
    if (json.is_boolean()) {
        return ControlResult<ControlValue>::Ok(ControlValue::from_bool(json.get<bool>()));
    }
    if (json.is_number_integer()) {
        return ControlResult<ControlValue>::Ok(ControlValue::from_int64(json.get<std::int64_t>()));
    }
    if (json.is_number_float()) {
        const auto value = json.get<double>();
        if (!std::isfinite(value)) {
            return ControlResult<ControlValue>::Error(
                ErrorCode::kInvalidArgument,
                "control value JSON number must be finite");
        }
        return ControlResult<ControlValue>::Ok(ControlValue::from_double(value));
    }
    if (json.is_string()) {
        return ControlResult<ControlValue>::Ok(ControlValue::from_string(json.get<std::string>()));
    }
    return ControlResult<ControlValue>::Error(ErrorCode::kTypeMismatch,
                                              "control value supports only scalar JSON types");
}

nlohmann::json control_map_to_json(const ControlMap& values) {
    nlohmann::json object = nlohmann::json::object();
    for (const auto& [key, value] : values) {
        object[key] = control_value_to_json(value);
    }
    return object;
}

ControlResult<ControlMap> control_map_from_json(const nlohmann::json& json) {
    if (!json.is_object()) {
        return ControlResult<ControlMap>::Error(ErrorCode::kTypeMismatch,
                                                "control map JSON must be an object");
    }

    ControlMap values;
    for (const auto& [key, value] : json.items()) {
        if (key.empty()) {
            return ControlResult<ControlMap>::Error(ErrorCode::kInvalidArgument,
                                                    "control map key must not be empty");
        }
        auto decoded = control_value_from_json(value);
        if (decoded.is_error()) return ControlResult<ControlMap>::Error(decoded.status());
        values.emplace(key, std::move(decoded).value());
    }
    return ControlResult<ControlMap>::Ok(std::move(values));
}

IterationState::IterationState(std::string node_id)
    : node_id_(std::move(node_id)), started_at_(std::chrono::steady_clock::now()) {
    set_attribute("node_id", node_id_);
}

std::chrono::milliseconds IterationState::elapsed() const noexcept {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - started_at_);
}

void IterationState::record_iteration() {
    ++iterations_;
    set_attribute("iteration_count", std::to_string(iterations_));
}

void IterationState::mark_completed(std::string reason) {
    status_ = ControlRunStatus::kCompleted;
    stop_reason_ = std::move(reason);
    set_attribute("stop_reason", stop_reason_);
}

void IterationState::mark_stopped(std::string reason) {
    status_ = ControlRunStatus::kStopped;
    stop_reason_ = std::move(reason);
    set_attribute("stop_reason", stop_reason_);
}

void IterationState::mark_cancelled() {
    status_ = ControlRunStatus::kCancelled;
    stop_reason_ = std::string(kStopReasonCancelled);
    set_attribute("stop_reason", stop_reason_);
}

void IterationState::mark_paused(std::string reason) {
    status_ = ControlRunStatus::kPaused;
    stop_reason_ = reason.empty() ? std::string(kStopReasonPaused) : std::move(reason);
    set_attribute("stop_reason", stop_reason_);
}

void IterationState::mark_failed(std::string reason) {
    status_ = ControlRunStatus::kFailed;
    stop_reason_ = std::move(reason);
    set_attribute("stop_reason", stop_reason_);
}

void IterationState::set_attribute(std::string key, std::string value) {
    if (key.empty()) return;
    attributes_[std::move(key)] = std::move(value);
}

std::string IterationState::attribute(std::string_view key) const {
    const auto it = attributes_.find(std::string(key));
    return it == attributes_.end() ? std::string{} : it->second;
}

StopCondition::StopCondition(ControlRunOptions options) : options_(std::move(options)) {}

Status StopCondition::validate(std::string_view node_id) const noexcept {
    if (options_.max_iterations == 0) {
        return control_error(ErrorCode::kInvalidArgument,
                             "max_iterations must be greater than zero",
                             std::string(node_id),
                             "max_iterations",
                             "Set a finite positive guard for every control loop.");
    }
    if (options_.max_elapsed.has_value() && options_.max_elapsed->count() <= 0) {
        return control_error(ErrorCode::kInvalidArgument,
                             "max_elapsed must be greater than zero",
                             std::string(node_id),
                             "max_elapsed",
                             "Use a positive monotonic-clock duration.");
    }
    return Status::Ok();
}

StopDecision StopCondition::evaluate(const IterationState& state) const noexcept {
    if (options_.cancellation.has_value() && options_.cancellation->is_cancelled()) {
        return StopDecision{true, ControlRunStatus::kCancelled, std::string(kStopReasonCancelled)};
    }
    if (options_.pause.has_value() && options_.pause->is_pause_requested()) {
        auto reason = options_.pause->reason();
        if (reason.empty()) reason = std::string(kStopReasonPaused);
        return StopDecision{true, ControlRunStatus::kPaused, std::move(reason)};
    }
    if (state.iterations() >= options_.max_iterations) {
        return StopDecision{true, ControlRunStatus::kStopped, std::string(kStopReasonMaxIterations)};
    }
    if (options_.max_elapsed.has_value() && state.elapsed() >= *options_.max_elapsed) {
        return StopDecision{true, ControlRunStatus::kStopped, std::string(kStopReasonMaxElapsed)};
    }
    return StopDecision{};
}

IfNode::IfNode(std::string node_id) : node_id_(std::move(node_id)) {}

ControlResult<ControlValue> IfNode::execute(bool condition,
                                            const Branch& then_branch,
                                            const Branch& else_branch) const {
    auto valid = validate_node_id(node_id_);
    if (!valid.ok()) return ControlResult<ControlValue>::Error(std::move(valid));

    const auto& branch = condition ? then_branch : else_branch;
    auto branch_status = validate_handler(static_cast<bool>(branch),
                                          node_id_,
                                          condition ? "then_branch" : "else_branch");
    if (!branch_status.ok()) return ControlResult<ControlValue>::Error(std::move(branch_status));

    auto result = branch();
    if (result.is_error()) {
        return ControlResult<ControlValue>::Error(
            wrap_child_status(result.status(),
                              node_id_,
                              condition ? "then_branch" : "else_branch"));
    }
    return result;
}

ForEachNode::ForEachNode(std::string node_id) : node_id_(std::move(node_id)) {}

ControlResult<ControlFlowResult> ForEachNode::execute(const std::vector<ControlValue>& values,
                                                      const Body& body,
                                                      ControlRunOptions options) const {
    auto valid = validate_node_id(node_id_);
    if (!valid.ok()) return ControlResult<ControlFlowResult>::Error(std::move(valid));

    auto body_status = validate_handler(static_cast<bool>(body), node_id_, "body");
    if (!body_status.ok()) return ControlResult<ControlFlowResult>::Error(std::move(body_status));

    StopCondition stop(std::move(options));
    auto stop_status = stop.validate(node_id_);
    if (!stop_status.ok()) return ControlResult<ControlFlowResult>::Error(std::move(stop_status));

    IterationState state(node_id_);
    std::vector<ControlValue> outputs;
    outputs.reserve(values.size());

    if (values.empty()) {
        state.mark_completed(std::string(kStopReasonInputExhausted));
        return ControlResult<ControlFlowResult>::Ok(
            ControlFlowResult{state.status(), state.stop_reason(), std::move(state), std::move(outputs)});
    }

    for (std::size_t i = 0; i < values.size(); ++i) {
        const auto decision = stop.evaluate(state);
        if (decision.should_stop) {
            if (decision.status == ControlRunStatus::kCancelled) {
                state.mark_cancelled();
            } else if (decision.status == ControlRunStatus::kPaused) {
                state.mark_paused(decision.reason);
            } else {
                state.mark_stopped(decision.reason);
            }
            return ControlResult<ControlFlowResult>::Ok(
                ControlFlowResult{state.status(), state.stop_reason(), std::move(state), std::move(outputs)});
        }

        state.set_attribute("last_index", std::to_string(i));
        state.set_attribute("last_value", values[i].describe());
        auto item_output = body(ForEachItem{i, values[i]});
        if (item_output.is_error()) {
            state.mark_failed();
            return ControlResult<ControlFlowResult>::Error(
                wrap_child_status(item_output.status(), node_id_, "body"));
        }
        outputs.push_back(std::move(item_output).value());
        state.record_iteration();
    }

    const auto final_decision = stop.evaluate(state);
    if (final_decision.should_stop && final_decision.status == ControlRunStatus::kCancelled) {
        state.mark_cancelled();
    } else if (final_decision.should_stop && final_decision.status == ControlRunStatus::kPaused) {
        state.mark_paused(final_decision.reason);
    } else {
        state.mark_completed(std::string(kStopReasonInputExhausted));
    }
    return ControlResult<ControlFlowResult>::Ok(
        ControlFlowResult{state.status(), state.stop_reason(), std::move(state), std::move(outputs)});
}

WhileNode::WhileNode(std::string node_id) : node_id_(std::move(node_id)) {}

ControlResult<ControlFlowResult> WhileNode::execute(const Predicate& predicate,
                                                    const Body& body,
                                                    ControlRunOptions options) const {
    auto valid = validate_node_id(node_id_);
    if (!valid.ok()) return ControlResult<ControlFlowResult>::Error(std::move(valid));

    auto predicate_status = validate_handler(static_cast<bool>(predicate), node_id_, "predicate");
    if (!predicate_status.ok()) {
        return ControlResult<ControlFlowResult>::Error(std::move(predicate_status));
    }
    auto body_status = validate_handler(static_cast<bool>(body), node_id_, "body");
    if (!body_status.ok()) return ControlResult<ControlFlowResult>::Error(std::move(body_status));

    StopCondition stop(std::move(options));
    auto stop_status = stop.validate(node_id_);
    if (!stop_status.ok()) return ControlResult<ControlFlowResult>::Error(std::move(stop_status));

    IterationState state(node_id_);
    std::vector<ControlValue> outputs;

    for (;;) {
        const auto pre_decision = stop.evaluate(state);
        if (pre_decision.should_stop) {
            if (pre_decision.status == ControlRunStatus::kCancelled) {
                state.mark_cancelled();
            } else if (pre_decision.status == ControlRunStatus::kPaused) {
                state.mark_paused(pre_decision.reason);
            } else {
                state.mark_stopped(pre_decision.reason);
            }
            return ControlResult<ControlFlowResult>::Ok(
                ControlFlowResult{state.status(), state.stop_reason(), std::move(state), std::move(outputs)});
        }

        auto keep_running = predicate(state);
        if (keep_running.is_error()) {
            state.mark_failed();
            return ControlResult<ControlFlowResult>::Error(
                wrap_child_status(keep_running.status(), node_id_, "predicate"));
        }
        if (!keep_running.value()) {
            state.mark_completed(std::string(kStopReasonPredicateFalse));
            return ControlResult<ControlFlowResult>::Ok(
                ControlFlowResult{state.status(), state.stop_reason(), std::move(state), std::move(outputs)});
        }

        auto body_result = body(state);
        if (!body_result.ok()) {
            state.mark_failed();
            return ControlResult<ControlFlowResult>::Error(
                wrap_child_status(body_result, node_id_, "body"));
        }
        state.record_iteration();
    }
}

SubWorkflowNode::SubWorkflowNode(std::string node_id, std::string workflow_id)
    : node_id_(std::move(node_id)), workflow_id_(std::move(workflow_id)) {}

ControlResult<SubWorkflowResult> SubWorkflowNode::execute(const ControlMap& inputs,
                                                          const Handler& handler) const {
    auto valid = validate_node_id(node_id_);
    if (!valid.ok()) return ControlResult<SubWorkflowResult>::Error(std::move(valid));
    if (workflow_id_.empty()) {
        return ControlResult<SubWorkflowResult>::Error(
            control_error(ErrorCode::kInvalidArgument,
                          "subworkflow id must not be empty",
                          node_id_,
                          "workflow_id",
                          "Pass a stable compiled subworkflow id."));
    }
    auto handler_status = validate_handler(static_cast<bool>(handler), node_id_, "subworkflow");
    if (!handler_status.ok()) return ControlResult<SubWorkflowResult>::Error(std::move(handler_status));

    IterationState state(node_id_);
    state.set_attribute("workflow_id", workflow_id_);
    state.set_attribute("input_count", std::to_string(inputs.size()));

    auto outputs = handler(inputs, state);
    if (outputs.is_error()) {
        state.mark_failed();
        return ControlResult<SubWorkflowResult>::Error(
            wrap_child_status(outputs.status(), node_id_, "subworkflow:" + workflow_id_));
    }

    state.record_iteration();
    state.set_attribute("output_count", std::to_string(outputs.value().size()));
    state.mark_completed();
    return ControlResult<SubWorkflowResult>::Ok(SubWorkflowResult{
        workflow_id_,
        std::move(outputs).value(),
        std::move(state),
    });
}

}  // namespace openocean::control
