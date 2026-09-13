/// @file run_context.cpp
/// @brief RunContext 的实现。

#include "openocean/runtime/run_context.hpp"

#include <algorithm>
#include <chrono>
#include <unordered_set>
#include <utility>

#include "openocean/memory/pool_policy.hpp"
#include "openocean/runtime/execution_context.hpp"

namespace openocean {
namespace runtime {

namespace {

constexpr std::size_t kMaxCheckpointDataEntries = 4096;
constexpr std::size_t kMaxCheckpointDataBytes = std::size_t{64} * 1024U * 1024U;
constexpr std::size_t kMaxCheckpointStorageKeyBytes = 4096;

std::string data_key(const ContextAddress& context, const std::string& node_id,
                     const std::string& pin_id, const std::string& schema_id,
                     const std::string& type_id) {
    return context.canonical() + '\x1f' + node_id + '\x1f' + pin_id + '\x1f' + schema_id + '\x1f' +
           type_id;
}

void normalize_node_ids(std::vector<std::string>& ids) {
    ids.erase(
        std::remove_if(ids.begin(), ids.end(), [](const std::string& id) { return id.empty(); }),
        ids.end());
    std::sort(ids.begin(), ids.end());
    ids.erase(std::unique(ids.begin(), ids.end()), ids.end());
}

trace::TraceEvent make_trace_event(const ExecutionEvent& event) {
    trace::TraceEvent trace_event;
    trace_event.importance = trace::TraceImportance::kAuditCritical;
    trace_event.run_id = event.run_id;
    trace_event.node_id = event.node_id;
    trace_event.attributes["task_id"] = std::to_string(event.task_id);
    if (!event.graph_id.empty()) trace_event.attributes["graph_id"] = event.graph_id;
    if (!event.plan_id.empty()) trace_event.attributes["plan_id"] = event.plan_id;
    if (!event.manifest_node_id.empty()) {
        trace_event.attributes["manifest_node_id"] = event.manifest_node_id;
    }
    if (!event.plugin_id.empty()) trace_event.attributes["plugin_id"] = event.plugin_id;
    if (!event.schema_id.empty()) trace_event.attributes["schema_id"] = event.schema_id;
    if (!event.type_id.empty()) trace_event.attributes["type_id"] = event.type_id;
    if (!event.adapter_id.empty()) trace_event.attributes["adapter_id"] = event.adapter_id;
    if (!event.dataset_mapping_id.empty()) {
        trace_event.attributes["dataset_mapping_id"] = event.dataset_mapping_id;
    }
    if (!event.node_name.empty()) trace_event.attributes["node_name"] = event.node_name;

    switch (event.type) {
        case ExecutionEvent::Type::kTaskStarted:
            trace_event.channel = trace::TraceChannel::kNode;
            trace_event.name = "node.started";
            break;
        case ExecutionEvent::Type::kTaskCompleted:
            trace_event.channel = trace::TraceChannel::kNode;
            trace_event.name = "node.completed";
            break;
        case ExecutionEvent::Type::kTaskFailed:
            trace_event.channel = trace::TraceChannel::kNode;
            trace_event.name = "node.failed";
            trace_event.attributes["message"] = event.message;
            break;
        case ExecutionEvent::Type::kTaskCancelled:
            trace_event.channel = trace::TraceChannel::kNode;
            trace_event.name = "node.cancelled";
            break;
        case ExecutionEvent::Type::kTaskSkippedByCache:
            trace_event.channel = trace::TraceChannel::kCache;
            trace_event.name = "cache.hit";
            trace_event.attributes["cache_key"] = event.message;
            break;
        case ExecutionEvent::Type::kTaskSkippedByResume:
            trace_event.channel = trace::TraceChannel::kControl;
            trace_event.name = "resume.node_skipped";
            trace_event.attributes["checkpoint_id"] = event.message;
            break;
        case ExecutionEvent::Type::kTaskSkippedByControl:
            trace_event.channel = trace::TraceChannel::kControl;
            trace_event.name = "control.node_skipped";
            trace_event.attributes["reason"] = event.message;
            break;
        case ExecutionEvent::Type::kControlOutcomeRouted:
            trace_event.channel = trace::TraceChannel::kControl;
            trace_event.name = "control.outcome_routed";
            trace_event.attributes["outcome_id"] = event.outcome_id;
            trace_event.attributes["outcome_class"] = event.outcome_class;
            trace_event.attributes["route_kind"] = event.route_kind;
            trace_event.attributes["target_node_id"] = event.target_node_id;
            trace_event.attributes["target_pin_id"] = event.target_pin_id;
            trace_event.attributes["failure_handled"] = event.failure_handled ? "true" : "false";
            break;
        case ExecutionEvent::Type::kGraphTerminalEntered:
            trace_event.channel = trace::TraceChannel::kControl;
            trace_event.name = "graph.terminal_entered";
            trace_event.attributes["route_kind"] = event.route_kind;
            trace_event.attributes["message"] = event.message;
            break;
        case ExecutionEvent::Type::kRunStarted:
            trace_event.channel = trace::TraceChannel::kRuntime;
            trace_event.name = "run.started";
            break;
        case ExecutionEvent::Type::kRunCompleted:
            trace_event.channel = trace::TraceChannel::kRuntime;
            trace_event.name = "run.completed";
            if (!event.message.empty()) {
                trace_event.attributes["outcome"] = event.message;
            }
            break;
        case ExecutionEvent::Type::kRunFailed:
            trace_event.channel = trace::TraceChannel::kRuntime;
            trace_event.name = "run.failed";
            break;
        case ExecutionEvent::Type::kRunCancelled:
            trace_event.channel = trace::TraceChannel::kControl;
            trace_event.name = "run.cancelled";
            break;
        case ExecutionEvent::Type::kRunPaused:
            trace_event.channel = trace::TraceChannel::kControl;
            trace_event.name = "run.paused";
            trace_event.attributes["reason"] = event.message;
            break;
    }
    return trace_event;
}

}  // namespace

RunContext::RunContext(std::string run_id, std::string workflow_name)
    : run_id_(std::move(run_id)),
      workflow_name_(std::move(workflow_name)),
      task_pool_(memory::PoolPolicy{.max_capacity = 256}) {
    // 设置日志的 Run ID
    logger_.set_run_id(run_id_);
    logger_.info("RunContext 创建: " + workflow_name_);
}

RunContext::~RunContext() {
    logger_.info("RunContext 销毁: " + workflow_name_);
    // 资源在成员析构时自动释放
}

memory::ObjectPool<Task>& RunContext::task_pool() { return task_pool_; }

resource::ResourceManager& RunContext::resource_manager() {
    return external_resource_manager_ != nullptr ? *external_resource_manager_
                                                 : owned_resource_manager_;
}

diagnostics::DiagnosticSink& RunContext::diagnostic_sink() { return diagnostic_sink_; }

logging::Logger& RunContext::logger() { return logger_; }

void RunContext::emit_event(const ExecutionEvent& event) const noexcept {
    std::lock_guard<std::mutex> lock(event_mutex_);
    if (trace_recorder_ && trace_recorder_->enabled()) {
        try {
            auto converted = make_trace_event(event);
            const auto provenance = node_provenance_attributes(event.node_id);
            for (const auto& [key, value] : provenance) {
                if (key.starts_with("language.")) converted.attributes.emplace(key, value);
            }
            const auto status = trace_recorder_->record(std::move(converted));
            if (!status.ok()) last_trace_status_ = status;
        } catch (const std::exception&) {
            last_trace_status_ =
                Status::Error(ErrorCode::kResourceExhausted, "Execution trace conversion failed",
                              "runtime.events");
        }
    }
    if (!event_sink_) return;
    try {
        event_sink_(event);
    } catch (...) {
        last_trace_status_ = Status::Error(ErrorCode::kRuntimeError, "Execution event sink failed",
                                           "runtime.events");
    }
}

Status RunContext::record_trace_event(trace::TraceEvent event) const noexcept {
    std::lock_guard<std::mutex> lock(event_mutex_);
    if (!trace_recorder_) return Status::Ok();
    if (event.run_id.empty()) event.run_id = run_id_;
    const auto status = trace_recorder_->record(std::move(event));
    if (!status.ok()) last_trace_status_ = status;
    return status;
}

void RunContext::set_trace_recorder(std::shared_ptr<trace::TraceRecorder> recorder) noexcept {
    std::lock_guard<std::mutex> lock(event_mutex_);
    trace_recorder_ = std::move(recorder);
    trace_summary_.reset();
    last_trace_status_ = Status::Ok();
}

std::shared_ptr<trace::TraceRecorder> RunContext::shared_trace_recorder() const noexcept {
    std::lock_guard<std::mutex> lock(event_mutex_);
    return trace_recorder_;
}

bool RunContext::trace_enabled() const noexcept {
    std::lock_guard<std::mutex> lock(event_mutex_);
    return trace_recorder_ && trace_recorder_->enabled();
}

Status RunContext::finalize_trace() noexcept {
    std::lock_guard<std::mutex> lock(event_mutex_);
    if (!trace_recorder_) return last_trace_status_;
    auto result = trace_recorder_->finish();
    if (result.is_error()) {
        last_trace_status_ = result.status();
        return last_trace_status_;
    }
    trace_summary_ = std::move(result).value();
    return last_trace_status_;
}

std::optional<trace::TraceSummary> RunContext::trace_summary() const {
    std::lock_guard<std::mutex> lock(event_mutex_);
    return trace_summary_;
}

Status RunContext::last_trace_status() const {
    std::lock_guard<std::mutex> lock(event_mutex_);
    return last_trace_status_;
}

void RunContext::put_data(const std::string& node_id, const std::string& pin_id,
                          const std::string& schema_id, const std::string& type_id,
                          DataPayload payload) {
    put_data(ContextAddress::root(), node_id, pin_id, schema_id, type_id, std::move(payload));
}

void RunContext::put_data(const ContextAddress& context, const std::string& node_id,
                          const std::string& pin_id, const std::string& schema_id,
                          const std::string& type_id, DataPayload payload) {
    std::lock_guard<std::mutex> lock(data_mutex_);
    data_store_[data_key(context, node_id, pin_id, schema_id, type_id)] = std::move(payload);
}

bool RunContext::has_data(const std::string& node_id, const std::string& pin_id,
                          const std::string& schema_id, const std::string& type_id) const {
    return has_data(ContextAddress::root(), node_id, pin_id, schema_id, type_id);
}

bool RunContext::has_data(const ContextAddress& context, const std::string& node_id,
                          const std::string& pin_id, const std::string& schema_id,
                          const std::string& type_id) const {
    std::lock_guard<std::mutex> lock(data_mutex_);
    return data_store_.find(data_key(context, node_id, pin_id, schema_id, type_id)) !=
           data_store_.end();
}

RunContext::DataPayload RunContext::get_data(const std::string& node_id, const std::string& pin_id,
                                             const std::string& schema_id,
                                             const std::string& type_id) const {
    return get_data(ContextAddress::root(), node_id, pin_id, schema_id, type_id);
}

RunContext::DataPayload RunContext::get_data(const ContextAddress& context,
                                             const std::string& node_id, const std::string& pin_id,
                                             const std::string& schema_id,
                                             const std::string& type_id) const {
    std::lock_guard<std::mutex> lock(data_mutex_);
    const auto it = data_store_.find(data_key(context, node_id, pin_id, schema_id, type_id));
    if (it == data_store_.end()) return {};
    return it->second;
}

void RunContext::erase_node_data(const std::vector<std::string>& node_ids) {
    const std::unordered_set<std::string> owned(node_ids.begin(), node_ids.end());
    std::lock_guard<std::mutex> lock(data_mutex_);
    for (const auto& id : node_ids) fixed_node_payloads_.erase(id);
    std::erase_if(data_store_, [&](const auto& entry) {
        const auto first = entry.first.find('\x1f');
        if (first == std::string::npos) return false;
        const auto second = entry.first.find('\x1f', first + 1);
        return second != std::string::npos &&
               owned.contains(entry.first.substr(first + 1, second - first - 1));
    });
}

std::map<std::string, RunContext::DataPayload> RunContext::checkpoint_data() const {
    std::lock_guard<std::mutex> lock(data_mutex_);
    return {data_store_.begin(), data_store_.end()};
}

std::map<std::string, RunContext::DataPayload> RunContext::checkpoint_node_data(
    const std::vector<std::string>& node_ids) const {
    const std::unordered_set<std::string> owned(node_ids.begin(), node_ids.end());
    std::map<std::string, DataPayload> result;
    std::lock_guard<std::mutex> lock(data_mutex_);
    for (const auto& [key, payload] : data_store_) {
        const auto first = key.find('\x1f');
        const auto second = key.find('\x1f', first == std::string::npos ? first : first + 1);
        if (first != std::string::npos && second != std::string::npos &&
            owned.contains(key.substr(first + 1, second - first - 1)))
            result.emplace(key, payload);
    }
    return result;
}

Status RunContext::restore_node_checkpoint_data(
    const std::vector<std::string>& node_ids, std::map<std::string, DataPayload> entries) noexcept {
    const std::unordered_set<std::string> owned(node_ids.begin(), node_ids.end());
    if (entries.size() > kMaxCheckpointDataEntries)
        return Status::Error(ErrorCode::kResourceExhausted,
                             "Checkpoint contains too many owned data entries",
                             "runtime.run_context.checkpoint_data");
    std::size_t total_bytes = 0;
    for (const auto& [key, payload] : entries) {
        const auto first = key.find('\x1f');
        const auto second = key.find('\x1f', first == std::string::npos ? first : first + 1);
        if (key.empty() || key.size() > kMaxCheckpointStorageKeyBytes ||
            std::count(key.begin(), key.end(), '\x1f') != 4 || first == std::string::npos ||
            second == std::string::npos ||
            !owned.contains(key.substr(first + 1, second - first - 1)))
            return Status::Error(ErrorCode::kSchemaViolation,
                                 "Checkpoint contains data outside its owned nodes",
                                 "runtime.run_context.checkpoint_data");
        if (payload.size() >
            kMaxCheckpointDataBytes - std::min(total_bytes, kMaxCheckpointDataBytes))
            return Status::Error(ErrorCode::kResourceExhausted,
                                 "Checkpoint owned data exceeds 64 MiB",
                                 "runtime.run_context.checkpoint_data");
        total_bytes += payload.size();
    }
    std::lock_guard<std::mutex> lock(data_mutex_);
    std::erase_if(data_store_, [&](const auto& entry) {
        const auto first = entry.first.find('\x1f');
        const auto second =
            entry.first.find('\x1f', first == std::string::npos ? first : first + 1);
        return first != std::string::npos && second != std::string::npos &&
               owned.contains(entry.first.substr(first + 1, second - first - 1));
    });
    data_store_.insert(entries.begin(), entries.end());
    return Status::Ok();
}

Status RunContext::restore_checkpoint_data(std::map<std::string, DataPayload> entries) noexcept {
    if (entries.size() > kMaxCheckpointDataEntries) {
        return Status::Error(ErrorCode::kResourceExhausted,
                             "Checkpoint contains too many scoped data entries",
                             "runtime.run_context.checkpoint_data");
    }
    std::size_t total_bytes = 0;
    for (const auto& [key, payload] : entries) {
        if (key.empty() || key.size() > kMaxCheckpointStorageKeyBytes ||
            std::count(key.begin(), key.end(), '\x1f') != 4) {
            return Status::Error(ErrorCode::kSchemaViolation,
                                 "Checkpoint contains an invalid scoped data key",
                                 "runtime.run_context.checkpoint_data");
        }
        if (payload.size() >
            kMaxCheckpointDataBytes - std::min(total_bytes, kMaxCheckpointDataBytes)) {
            return Status::Error(ErrorCode::kResourceExhausted,
                                 "Checkpoint scoped data exceeds 64 MiB",
                                 "runtime.run_context.checkpoint_data");
        }
        total_bytes += payload.size();
    }
    std::lock_guard<std::mutex> lock(data_mutex_);
    data_store_.clear();
    data_store_.insert(entries.begin(), entries.end());
    return Status::Ok();
}

void RunContext::set_data_input_bindings(const std::string& node_id,
                                         std::vector<DataInputBinding> bindings) {
    std::lock_guard<std::mutex> lock(data_mutex_);
    input_bindings_[node_id] = std::move(bindings);
}

std::vector<DataInputBinding> RunContext::data_input_bindings(const std::string& node_id) const {
    std::lock_guard<std::mutex> lock(data_mutex_);
    const auto it = input_bindings_.find(node_id);
    if (it == input_bindings_.end()) return {};
    return it->second;
}

void RunContext::set_fixed_node_payload(const std::string& node_id, DataPayload payload) {
    std::lock_guard<std::mutex> lock(data_mutex_);
    fixed_node_payloads_[node_id] = std::move(payload);
}

std::optional<RunContext::DataPayload> RunContext::fixed_node_payload(
    const std::string& node_id) const {
    std::lock_guard<std::mutex> lock(data_mutex_);
    const auto found = fixed_node_payloads_.find(node_id);
    return found == fixed_node_payloads_.end() ? std::nullopt
                                               : std::optional<DataPayload>(found->second);
}

void RunContext::erase_fixed_node_payloads(const std::vector<std::string>& node_ids) {
    std::lock_guard<std::mutex> lock(data_mutex_);
    for (const auto& id : node_ids) fixed_node_payloads_.erase(id);
}

void RunContext::erase_data_input_bindings(const std::vector<std::string>& node_ids) {
    std::lock_guard<std::mutex> lock(data_mutex_);
    for (const auto& id : node_ids) input_bindings_.erase(id);
}

void RunContext::clear_data_input_bindings() {
    std::lock_guard<std::mutex> lock(data_mutex_);
    input_bindings_.clear();
}

void RunContext::mark_cached_node(std::string node_id) {
    std::lock_guard<std::mutex> lock(cache_mutex_);
    cached_nodes_.insert(std::move(node_id));
}

bool RunContext::is_cached_node(const std::string& node_id) const {
    std::lock_guard<std::mutex> lock(cache_mutex_);
    return cached_nodes_.find(node_id) != cached_nodes_.end();
}

void RunContext::set_cache_key(std::string node_id, cache::CacheKey key) {
    std::lock_guard<std::mutex> lock(cache_mutex_);
    cache_keys_[std::move(node_id)] = std::move(key);
}

std::optional<cache::CacheKey> RunContext::cache_key_for_node(const std::string& node_id) const {
    std::lock_guard<std::mutex> lock(cache_mutex_);
    const auto it = cache_keys_.find(node_id);
    if (it == cache_keys_.end()) return std::nullopt;
    return it->second;
}

void RunContext::clear_cache_keys() {
    std::lock_guard<std::mutex> lock(cache_mutex_);
    cache_keys_.clear();
}

void RunContext::set_run_snapshot_path(std::filesystem::path path) {
    run_snapshot_path_ = std::move(path);
    last_run_snapshot_status_ = Status::Ok();
}

void RunContext::set_last_run_snapshot_status(Status status) noexcept {
    last_run_snapshot_status_ = std::move(status);
}

void RunContext::set_external_control(std::shared_ptr<RunControl> control) noexcept {
    external_control_ = std::move(control);
}

void RunContext::request_cancel() noexcept {
    if (external_control_) {
        external_control_->request_cancel();
        lifecycle_state_.store(RunLifecycleState::kCancelling, std::memory_order_release);
        return;
    }
    cancel_source_.cancel();
    pause_source_.request_resume();
    lifecycle_state_.store(RunLifecycleState::kCancelling, std::memory_order_release);
}

void RunContext::request_pause(std::string reason) {
    if (external_control_) {
        if (external_control_->cancel_requested()) return;
        external_control_->request_pause(std::move(reason));
        lifecycle_state_.store(RunLifecycleState::kPausing, std::memory_order_release);
        return;
    }
    if (cancel_source_.is_cancelled()) return;
    pause_source_.request_pause(std::move(reason));
    lifecycle_state_.store(RunLifecycleState::kPausing, std::memory_order_release);
}

void RunContext::request_resume() noexcept {
    if (external_control_) {
        external_control_->request_resume();
        lifecycle_state_.store(RunLifecycleState::kResuming, std::memory_order_release);
        return;
    }
    pause_source_.request_resume();
    lifecycle_state_.store(RunLifecycleState::kResuming, std::memory_order_release);
}

bool RunContext::pause_requested() const noexcept {
    if (external_control_) return external_control_->pause_requested();
    return !cancel_source_.is_cancelled() && pause_source_.is_pause_requested();
}

std::string RunContext::pause_reason() const {
    if (external_control_) return external_control_->pause_reason();
    return pause_source_.reason();
}

void RunContext::mark_paused(std::string checkpoint_id) {
    if (external_control_) {
        if (!checkpoint_id.empty()) {
            external_control_->set_checkpoint_id(std::move(checkpoint_id));
        }
        lifecycle_state_.store(RunLifecycleState::kPaused, std::memory_order_release);
        return;
    }
    if (!checkpoint_id.empty()) {
        pause_source_.set_checkpoint_id(std::move(checkpoint_id));
    }
    lifecycle_state_.store(RunLifecycleState::kPaused, std::memory_order_release);
}

std::string RunContext::pause_checkpoint_id() const {
    if (external_control_) return external_control_->checkpoint_id();
    return pause_source_.checkpoint_id();
}

void RunContext::set_resume_checkpoint(ResumeCheckpoint checkpoint) {
    normalize_node_ids(checkpoint.completed_nodes);
    normalize_node_ids(checkpoint.pending_nodes);
    std::lock_guard<std::mutex> lock(resume_mutex_);
    resume_checkpoint_ = std::move(checkpoint);
    lifecycle_state_.store(RunLifecycleState::kResuming, std::memory_order_release);
}

void RunContext::set_language_checkpoint(std::string node_id, std::string checkpoint_json) {
    std::lock_guard<std::mutex> lock(resume_mutex_);
    language_checkpoints_.insert_or_assign(std::move(node_id), std::move(checkpoint_json));
}

std::map<std::string, std::string> RunContext::language_checkpoints() const {
    std::lock_guard<std::mutex> lock(resume_mutex_);
    return language_checkpoints_;
}

void RunContext::clear_resume_checkpoint() {
    std::lock_guard<std::mutex> lock(resume_mutex_);
    resume_checkpoint_.reset();
}

bool RunContext::resume_checkpoint_enabled() const {
    std::lock_guard<std::mutex> lock(resume_mutex_);
    return resume_checkpoint_.has_value();
}

bool RunContext::should_skip_resume_completed_node(const std::string& node_id) const {
    if (node_id.empty()) return false;
    std::lock_guard<std::mutex> lock(resume_mutex_);
    if (!resume_checkpoint_.has_value()) return false;
    return std::binary_search(resume_checkpoint_->completed_nodes.begin(),
                              resume_checkpoint_->completed_nodes.end(), node_id);
}

std::optional<ResumeCheckpoint> RunContext::resume_checkpoint() const {
    std::lock_guard<std::mutex> lock(resume_mutex_);
    return resume_checkpoint_;
}

void RunContext::set_node_provenance_attribute(std::string node_id, std::string key,
                                               std::string value) {
    if (node_id.empty() || key.empty()) return;
    std::lock_guard<std::mutex> lock(provenance_mutex_);
    node_provenance_attributes_[std::move(node_id)][std::move(key)] = std::move(value);
}

void RunContext::merge_node_provenance_attributes(std::string node_id,
                                                  std::map<std::string, std::string> attributes) {
    if (node_id.empty() || attributes.empty()) return;
    std::lock_guard<std::mutex> lock(provenance_mutex_);
    auto& target = node_provenance_attributes_[std::move(node_id)];
    for (auto& [key, value] : attributes) {
        if (!key.empty()) target[key] = std::move(value);
    }
}

std::map<std::string, std::string> RunContext::node_provenance_attributes(
    const std::string& node_id) const {
    std::lock_guard<std::mutex> lock(provenance_mutex_);
    const auto it = node_provenance_attributes_.find(node_id);
    if (it == node_provenance_attributes_.end()) return {};
    return it->second;
}

std::map<std::string, std::map<std::string, std::string>>
RunContext::all_node_provenance_attributes() const {
    std::lock_guard<std::mutex> lock(provenance_mutex_);
    return node_provenance_attributes_;
}

void RunContext::clear_node_provenance_attributes() {
    std::lock_guard<std::mutex> lock(provenance_mutex_);
    node_provenance_attributes_.clear();
}

}  // namespace runtime
}  // namespace openocean
