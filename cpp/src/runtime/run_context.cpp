/// @file run_context.cpp
/// @brief RunContext 的实现。

#include "openocean/runtime/run_context.hpp"
#include "openocean/memory/pool_policy.hpp"

#include <algorithm>
#include <utility>

namespace openocean {
namespace runtime {

namespace {

std::string data_key(const std::string& node_id,
                     const std::string& pin_id,
                     const std::string& schema_id,
                     const std::string& type_id) {
    return node_id + '\x1f' + pin_id + '\x1f' + schema_id + '\x1f' + type_id;
}

void normalize_node_ids(std::vector<std::string>& ids) {
    ids.erase(std::remove_if(ids.begin(), ids.end(), [](const std::string& id) {
                  return id.empty();
              }),
              ids.end());
    std::sort(ids.begin(), ids.end());
    ids.erase(std::unique(ids.begin(), ids.end()), ids.end());
}

}  // namespace

RunContext::RunContext(std::string run_id, std::string workflow_name)
    : run_id_(std::move(run_id))
    , workflow_name_(std::move(workflow_name))
    , task_pool_(memory::PoolPolicy{.max_capacity = 256})
{
    // 设置日志的 Run ID
    logger_.set_run_id(run_id_);
    logger_.info("RunContext 创建: " + workflow_name_);
}

RunContext::~RunContext() {
    logger_.info("RunContext 销毁: " + workflow_name_);
    // 资源在成员析构时自动释放
}

memory::ObjectPool<Task>& RunContext::task_pool() {
    return task_pool_;
}

resource::ResourceManager& RunContext::resource_manager() {
    return resource_manager_;
}

diagnostics::DiagnosticSink& RunContext::diagnostic_sink() {
    return diagnostic_sink_;
}

logging::Logger& RunContext::logger() {
    return logger_;
}

void RunContext::put_data(const std::string& node_id,
                          const std::string& pin_id,
                          const std::string& schema_id,
                          const std::string& type_id,
                          DataPayload payload) {
    std::lock_guard<std::mutex> lock(data_mutex_);
    data_store_[data_key(node_id, pin_id, schema_id, type_id)] = std::move(payload);
}

bool RunContext::has_data(const std::string& node_id,
                          const std::string& pin_id,
                          const std::string& schema_id,
                          const std::string& type_id) const {
    std::lock_guard<std::mutex> lock(data_mutex_);
    return data_store_.find(data_key(node_id, pin_id, schema_id, type_id)) != data_store_.end();
}

RunContext::DataPayload RunContext::get_data(const std::string& node_id,
                                             const std::string& pin_id,
                                             const std::string& schema_id,
                                             const std::string& type_id) const {
    std::lock_guard<std::mutex> lock(data_mutex_);
    const auto it = data_store_.find(data_key(node_id, pin_id, schema_id, type_id));
    if (it == data_store_.end()) return {};
    return it->second;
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
                              resume_checkpoint_->completed_nodes.end(),
                              node_id);
}

std::optional<ResumeCheckpoint> RunContext::resume_checkpoint() const {
    std::lock_guard<std::mutex> lock(resume_mutex_);
    return resume_checkpoint_;
}

void RunContext::set_node_provenance_attribute(std::string node_id,
                                               std::string key,
                                               std::string value) {
    if (node_id.empty() || key.empty()) return;
    std::lock_guard<std::mutex> lock(provenance_mutex_);
    node_provenance_attributes_[std::move(node_id)][std::move(key)] = std::move(value);
}

void RunContext::merge_node_provenance_attributes(
    std::string node_id,
    std::map<std::string, std::string> attributes) {
    if (node_id.empty() || attributes.empty()) return;
    std::lock_guard<std::mutex> lock(provenance_mutex_);
    auto& target = node_provenance_attributes_[std::move(node_id)];
    for (auto& [key, value] : attributes) {
        if (!key.empty()) target[std::move(key)] = std::move(value);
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
