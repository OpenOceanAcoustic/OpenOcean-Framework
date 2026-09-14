#include "openocean/debug/debug_controller.hpp"

#include <algorithm>
#include <set>

namespace openocean::debug {
namespace {

Status invalid(std::string message) {
    return Status::Error(ErrorCode::kInvalidArgument, std::move(message), "debug.controller");
}

DebugBoundaryKey boundary_key(const DebugBoundary& value) {
    return {
        value.kind,
        value.asset_id,
        value.call_site_path,
        (value.node_id.empty() ? contracts::NodeId{} : contracts::NodeId(value.node_id)),
        value.interface_asset_id,
        (value.method_id.empty() ? contracts::MethodId{} : contracts::MethodId(value.method_id)),
        (value.frame_id.empty() ? contracts::FrameId{} : contracts::FrameId(value.frame_id))};
}

Status validate_breakpoints(const std::vector<DebugBreakpoint>& values, std::size_t limit) {
    if (values.size() > limit) return invalid("debug breakpoint budget exceeded");
    std::set<std::string> ids;
    for (const auto& value : values) {
        if (value.breakpoint_id.empty() || value.breakpoint_id.find('\0') != std::string::npos)
            return invalid("debug breakpoint id is empty or malformed");
        if (!ids.insert(value.breakpoint_id).second)
            return invalid("duplicate debug breakpoint id");
        if (value.kind == DebugBreakpointKind::kEvent) {
            if (value.interface_asset_id.empty() || value.method_id.empty())
                return invalid("event breakpoint requires interface and method ids");
        } else if (value.node_id.empty()) {
            return invalid("node breakpoint requires node id");
        }
    }
    return Status::Ok();
}

Status validate_watches(std::vector<DebugWatch>& values, std::size_t limit) {
    if (values.size() > limit) return invalid("debug watch budget exceeded");
    std::set<std::string> ids;
    for (auto& value : values) {
        if (value.watch_id.empty() || value.watch_id.find('\0') != std::string::npos)
            return invalid("debug watch id is empty or malformed");
        if (!ids.insert(value.watch_id).second) return invalid("duplicate debug watch id");
        if (!value.path) {
            auto parsed = core::FieldPath::parse_legacy_dot(value.field_path);
            if (!parsed.ok()) return parsed.status();
            value.path = std::move(parsed).value();
        }
        if (value.field_path.find('\0') != std::string::npos)
            return invalid("debug watch field path is malformed");
        if (value.kind == DebugWatchKind::kEventPayload &&
            (value.interface_asset_id.empty() || value.method_id.empty())) {
            return invalid("event payload watch requires interface and method ids");
        }
    }
    return Status::Ok();
}

bool matches(const DebugBreakpoint& breakpoint, const DebugBoundary& boundary) {
    if (!breakpoint.asset_id.empty() && breakpoint.asset_id != boundary.asset_id) return false;
    if (!breakpoint.call_site_path.empty() && breakpoint.call_site_path != boundary.call_site_path)
        return false;
    if (breakpoint.kind == DebugBreakpointKind::kEvent) {
        return boundary.kind == DebugBoundaryKind::kBeforeEvent &&
               breakpoint.interface_asset_id == boundary.interface_asset_id &&
               breakpoint.method_id == boundary.method_id;
    }
    const auto expected = breakpoint.kind == DebugBreakpointKind::kBeforeNode
                              ? DebugBoundaryKind::kBeforeNode
                              : DebugBoundaryKind::kAfterNode;
    return boundary.kind == expected && breakpoint.node_id == boundary.node_id;
}

}  // namespace

std::string_view to_string(DebugBreakpointKind v) noexcept {
    switch (v) {
        case DebugBreakpointKind::kBeforeNode:
            return "before_node";
        case DebugBreakpointKind::kAfterNode:
            return "after_node";
        case DebugBreakpointKind::kEvent:
            return "event";
    }
    return "before_node";
}
std::string_view to_string(DebugBoundaryKind v) noexcept {
    switch (v) {
        case DebugBoundaryKind::kBeforeNode:
            return "before_node";
        case DebugBoundaryKind::kAfterNode:
            return "after_node";
        case DebugBoundaryKind::kBeforeEvent:
            return "before_event";
        case DebugBoundaryKind::kAfterEvent:
            return "after_event";
        case DebugBoundaryKind::kCallableEnter:
            return "callable_enter";
        case DebugBoundaryKind::kCallableReturn:
            return "callable_return";
        case DebugBoundaryKind::kStateCommit:
            return "state_commit";
        case DebugBoundaryKind::kStateRollback:
            return "state_rollback";
    }
    return "before_node";
}
std::string_view to_string(DebugSessionState v) noexcept {
    switch (v) {
        case DebugSessionState::kCreated:
            return "created";
        case DebugSessionState::kRunning:
            return "running";
        case DebugSessionState::kPaused:
            return "paused";
        case DebugSessionState::kCompleted:
            return "completed";
        case DebugSessionState::kFailed:
            return "failed";
        case DebugSessionState::kCanceled:
            return "canceled";
    }
    return "failed";
}
std::string_view to_string(DebugPauseReason v) noexcept {
    switch (v) {
        case DebugPauseReason::kNone:
            return "none";
        case DebugPauseReason::kBreakpoint:
            return "breakpoint";
        case DebugPauseReason::kStepComplete:
            return "step_complete";
        case DebugPauseReason::kExplicitRequest:
            return "explicit_request";
        case DebugPauseReason::kDiagnosticFailure:
            return "diagnostic_failure";
    }
    return "none";
}
std::string_view to_string(DebugStepMode v) noexcept {
    switch (v) {
        case DebugStepMode::kContinue:
            return "continue";
        case DebugStepMode::kStepInto:
            return "step_into";
        case DebugStepMode::kStepOver:
            return "step_over";
        case DebugStepMode::kStepEvent:
            return "step_event";
    }
    return "continue";
}
std::string_view to_string(DebugWatchKind v) noexcept {
    switch (v) {
        case DebugWatchKind::kNodeInput:
            return "node_input";
        case DebugWatchKind::kNodeOutput:
            return "node_output";
        case DebugWatchKind::kCallableParameter:
            return "callable_parameter";
        case DebugWatchKind::kCallableReturn:
            return "callable_return";
        case DebugWatchKind::kStateCell:
            return "state_cell";
        case DebugWatchKind::kEventPayload:
            return "event_payload";
    }
    return "node_input";
}

DebugController::DebugController(DebugSessionConfig config) : config_(std::move(config)) {
    status_.debug_session_id = config_.debug_session_id;
    status_.run_id = config_.run_id;
}

Result<std::shared_ptr<DebugController>> DebugController::create(DebugSessionConfig config) {
    if (config.debug_session_id.empty() || config.run_id.empty())
        return Result<std::shared_ptr<DebugController>>::Error(
            invalid("debug session and run ids are required"));
    auto validation = validate_breakpoints(config.breakpoints, config.max_breakpoints);
    if (!validation.ok()) return Result<std::shared_ptr<DebugController>>::Error(validation);
    validation = validate_watches(config.watches, config.max_watches);
    if (!validation.ok()) return Result<std::shared_ptr<DebugController>>::Error(validation);
    if (config.max_watch_preview_bytes == 0 || config.pause_timeout.count() <= 0)
        return Result<std::shared_ptr<DebugController>>::Error(
            invalid("debug budgets must be positive"));
    return Result<std::shared_ptr<DebugController>>::Ok(
        std::shared_ptr<DebugController>(new DebugController(std::move(config))));
}

Status DebugController::start() {
    std::lock_guard lock(mutex_);
    if (status_.state != DebugSessionState::kCreated)
        return invalid("debug session already started");
    status_.state = DebugSessionState::kRunning;
    return Status::Ok();
}

bool DebugController::should_pause_locked(const DebugBoundary& boundary,
                                          std::string& breakpoint_id) {
    const auto key = boundary_key(boundary);
    if (suppressed_boundary_.has_value()) {
        if (suppressed_boundary_ == key) return false;
        suppressed_boundary_.reset();
    }
    if (status_.step_mode == DebugStepMode::kStepOver) {
        return boundary.kind == DebugBoundaryKind::kAfterNode &&
               boundary.asset_id == step_origin_.asset_id &&
               boundary.frame_id == step_origin_.frame_id &&
               boundary.call_site_path == step_origin_.call_site_path &&
               boundary.node_id == step_origin_.node_id;
    }
    if (status_.step_mode == DebugStepMode::kStepInto) {
        if (boundary.kind == DebugBoundaryKind::kCallableEnter) {
            step_into_call_site_ = boundary.call_site_path;
            step_into_frame_ = boundary.frame_id;
            return false;
        }
        if (!step_into_call_site_.empty() && boundary.kind == DebugBoundaryKind::kBeforeNode &&
            boundary.call_site_path == step_into_call_site_ &&
            boundary.frame_id == step_into_frame_) {
            return true;
        }
        return boundary.kind == DebugBoundaryKind::kAfterNode &&
               boundary.asset_id == step_origin_.asset_id &&
               boundary.frame_id == step_origin_.frame_id &&
               boundary.call_site_path == step_origin_.call_site_path &&
               boundary.node_id == step_origin_.node_id;
    }
    if (status_.step_mode == DebugStepMode::kStepEvent)
        return boundary.kind == DebugBoundaryKind::kAfterEvent;
    const auto found = std::find_if(config_.breakpoints.begin(), config_.breakpoints.end(),
                                    [&](const auto& value) { return matches(value, boundary); });
    if (found == config_.breakpoints.end()) return false;
    breakpoint_id = found->breakpoint_id;
    return true;
}

Status DebugController::on_boundary(const DebugBoundary& boundary) {
    std::unique_lock lock(mutex_);
    if (status_.state == DebugSessionState::kCanceled)
        return Status::Error(ErrorCode::kCancelled, "debug session canceled");
    if (status_.state != DebugSessionState::kRunning) return Status::Ok();
    std::string breakpoint_id;
    if (!should_pause_locked(boundary, breakpoint_id)) return Status::Ok();
    status_.state = DebugSessionState::kPaused;
    status_.pause_reason =
        breakpoint_id.empty() ? DebugPauseReason::kStepComplete : DebugPauseReason::kBreakpoint;
    status_.breakpoint_id = std::move(breakpoint_id);
    status_.boundary = boundary;
    if (!status_.breakpoint_id.empty()) ++status_.breakpoint_hit_count;
    const auto resumed = condition_.wait_for(
        lock, config_.pause_timeout, [&] { return status_.state != DebugSessionState::kPaused; });
    if (!resumed) {
        status_.state = DebugSessionState::kCanceled;
        status_.message = "debug pause timeout";
        return Status::Error(ErrorCode::kCancelled, status_.message);
    }
    if (status_.state == DebugSessionState::kCanceled)
        return Status::Error(ErrorCode::kCancelled, "debug session canceled");
    return Status::Ok();
}

Status DebugController::resume_locked(DebugStepMode mode) {
    if (status_.state != DebugSessionState::kPaused) return invalid("debug session is not paused");
    suppressed_boundary_ = boundary_key(status_.boundary);
    step_origin_ = status_.boundary;
    step_into_call_site_.clear();
    step_into_frame_.clear();
    status_.step_mode = mode;
    status_.state = DebugSessionState::kRunning;
    ++status_.command_sequence;
    condition_.notify_all();
    return Status::Ok();
}

Status DebugController::continue_execution() {
    std::lock_guard l(mutex_);
    return resume_locked(DebugStepMode::kContinue);
}
Status DebugController::step_into() {
    std::lock_guard l(mutex_);
    return resume_locked(DebugStepMode::kStepInto);
}
Status DebugController::step_over() {
    std::lock_guard l(mutex_);
    return resume_locked(DebugStepMode::kStepOver);
}
Status DebugController::step_event() {
    std::lock_guard l(mutex_);
    return resume_locked(DebugStepMode::kStepEvent);
}
Status DebugController::cancel() {
    std::lock_guard l(mutex_);
    if (status_.state == DebugSessionState::kCompleted ||
        status_.state == DebugSessionState::kFailed)
        return invalid("debug session is terminal");
    status_.state = DebugSessionState::kCanceled;
    ++status_.command_sequence;
    condition_.notify_all();
    return Status::Ok();
}
void DebugController::complete(bool succeeded, std::string message) {
    std::lock_guard l(mutex_);
    if (status_.state != DebugSessionState::kCanceled)
        status_.state = succeeded ? DebugSessionState::kCompleted : DebugSessionState::kFailed;
    status_.message = std::move(message);
    condition_.notify_all();
}

Status DebugController::set_breakpoints(std::vector<DebugBreakpoint> values) {
    std::lock_guard l(mutex_);
    if (status_.state != DebugSessionState::kCreated && status_.state != DebugSessionState::kPaused)
        return invalid("breakpoints can only change while created or paused");
    auto s = validate_breakpoints(values, config_.max_breakpoints);
    if (s.ok()) config_.breakpoints = std::move(values);
    return s;
}
Status DebugController::set_watches(std::vector<DebugWatch> values) {
    std::lock_guard l(mutex_);
    if (status_.state != DebugSessionState::kCreated && status_.state != DebugSessionState::kPaused)
        return invalid("watches can only change while created or paused");
    auto s = validate_watches(values, config_.max_watches);
    if (s.ok()) config_.watches = std::move(values);
    return s;
}
DebugSessionStatus DebugController::status() const {
    std::lock_guard l(mutex_);
    return status_;
}
DebugSessionConfig DebugController::config() const {
    std::lock_guard l(mutex_);
    return config_;
}
void DebugController::push_call_frame(DebugCallFrame frame) {
    std::lock_guard l(mutex_);
    call_stack_.push_back(std::move(frame));
}
void DebugController::update_current_node(std::string frame_id, std::string node_id) {
    std::lock_guard l(mutex_);
    auto f = std::find_if(call_stack_.begin(), call_stack_.end(),
                          [&](const auto& v) { return v.frame_id == frame_id; });
    if (f != call_stack_.end()) {
        f->source_node_id = node_id;
        f->current_node_id = std::move(node_id);
    }
}
void DebugController::pop_call_frame(std::string_view frame_id) {
    std::lock_guard l(mutex_);
    auto f = std::find_if(call_stack_.begin(), call_stack_.end(),
                          [&](const auto& v) { return v.frame_id == frame_id; });
    if (f != call_stack_.end()) call_stack_.erase(f);
}
std::vector<DebugCallFrame> DebugController::call_stack() const {
    std::lock_guard l(mutex_);
    return call_stack_;
}
void DebugController::set_watch_values(std::vector<DebugWatchValue> values) {
    std::lock_guard l(mutex_);
    watch_values_ = std::move(values);
}
std::vector<DebugWatchValue> DebugController::watch_values() const {
    std::lock_guard l(mutex_);
    return watch_values_;
}

}  // namespace openocean::debug
