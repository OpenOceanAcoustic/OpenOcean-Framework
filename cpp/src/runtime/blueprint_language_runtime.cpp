#include "runtime_input_binding.hpp"
#include "openocean/runtime/blueprint_language_runtime.hpp"

#include <algorithm>
#include <charconv>
#include <exception>
#include <nlohmann/json.hpp>
#include <set>

#include "openocean/cache/cache_store.hpp"
#include "openocean/cache/fingerprint.hpp"
#include "openocean/debug/watch_capture.hpp"
#include "openocean/hashing/hash_builder.hpp"
#include "openocean/runtime/hybrid_token_executor.hpp"

namespace openocean::runtime {
namespace {

void emit_language_task(RunContext& context, const compiler::ExecutionPlan& plan,
                        const compiler::PlanNode& node, ExecutionEvent::Type type) {
    ExecutionEvent event;
    event.type = type;
    event.run_id = context.run_id();
    event.graph_id = plan.graph_id;
    event.plan_id = plan.id;
    event.node_id = node.node_id;
    event.manifest_node_id = node.manifest_node_id;
    event.plugin_id = node.plugin_id;
    event.timestamp = std::chrono::system_clock::now();
    context.emit_event(event);
}

struct LanguageTaskEvents {
    RunContext& context;
    const compiler::ExecutionPlan& plan;
    const compiler::PlanNode& node;
    int exceptions = std::uncaught_exceptions();
    bool deferred = false;
    LanguageTaskEvents(RunContext& ctx, const compiler::ExecutionPlan& p,
                       const compiler::PlanNode& n)
        : context(ctx), plan(p), node(n) {
        emit_language_task(context, plan, node, ExecutionEvent::Type::kTaskStarted);
    }
    ~LanguageTaskEvents() {
        if (!deferred)
            emit_language_task(context, plan, node,
                               std::uncaught_exceptions() > exceptions
                                   ? (context.cancellation_token().is_cancelled()
                                          ? ExecutionEvent::Type::kTaskCancelled
                                          : ExecutionEvent::Type::kTaskFailed)
                                   : ExecutionEvent::Type::kTaskCompleted);
    }
};

std::string state_address(std::string_view run_id, std::string_view call_path,
                          std::string_view state_id) {
    return std::to_string(run_id.size()) + ":" + std::string(run_id) + "/" +
           std::to_string(call_path.size()) + ":" + std::string(call_path) + "/" +
           std::string(state_id);
}

bool address_belongs_to_instance(std::string_view address, std::string_view run_id,
                                 std::string_view instance, bool descendants = true) {
    const auto prefix = std::to_string(run_id.size()) + ":" + std::string(run_id) + "/";
    if (!address.starts_with(prefix)) return false;
    address.remove_prefix(prefix.size());
    const auto separator = address.find(':');
    if (separator == std::string_view::npos) return false;
    std::size_t length = 0;
    const auto parsed = std::from_chars(address.data(), address.data() + separator, length);
    if (parsed.ec != std::errc{} || parsed.ptr != address.data() + separator ||
        length >= address.size() - separator)
        return false;
    const auto owner = address.substr(separator + 1, length);
    return owner == instance || (descendants && owner.starts_with(std::string(instance) + "/"));
}

std::string frame_identifier(std::string_view path, std::uint64_t invocation) {
    std::string prefix(path);
    if (prefix.size() > 64) {
        hashing::HashBuilder builder;
        builder.update("openocean.language_frame.v1");
        builder.update(path);
        prefix = "frame." + builder.finalize().to_hex();
    }
    return prefix + "#" + std::to_string(invocation);
}

bool matches_frame_identifier(std::string_view frame, std::string_view path) {
    const auto split = frame.rfind('#');
    if (split == std::string_view::npos) return false;
    const auto counter = frame.substr(split + 1);
    std::uint64_t invocation = 0;
    const auto parsed =
        std::from_chars(counter.data(), counter.data() + counter.size(), invocation);
    return parsed.ec == std::errc{} && parsed.ptr == counter.data() + counter.size() &&
           frame_identifier(path, invocation) == frame;
}

std::string instance_key(const std::string& path, const std::vector<std::string>& paths,
                         const std::vector<std::string>& keys) {
    if (!paths.empty() && path.starts_with(paths.back() + "/")) {
        const auto component = path.substr(paths.back().size() + 1);
        return keys.back() + "/" + std::to_string(component.size()) + ":" + component;
    }
    return std::to_string(path.size()) + ":" + path;
}

std::string language_program_identity(const compiler::LanguageProgram& program) {
    hashing::HashBuilder builder;
    builder.update("openocean.language_program_identity.v1");
    builder.update(nlohmann::json(program).dump());
    return builder.finalize().to_hex();
}

Status language_error(ErrorCode code, std::string message) {
    return Status::Error(code, std::move(message), "runtime.language");
}

const compiler::CompiledCallable* find_callable(const compiler::LanguageProgram& program,
                                                std::string_view asset_id) {
    const auto found = std::find_if(program.callables.begin(), program.callables.end(),
                                    [&](const auto& value) { return value.asset_id == asset_id; });
    return found == program.callables.end() ? nullptr : &*found;
}

const blueprint::StateCellSpec* find_state_cell(const compiler::CompiledCallable& callable,
                                                std::string_view state_id) {
    const auto found = std::find_if(callable.state_cells.begin(), callable.state_cells.end(),
                                    [&](const auto& value) { return value.id == state_id; });
    return found == callable.state_cells.end() ? nullptr : &*found;
}

RunContext::DataPayload encode_state_default(const nlohmann::json& value) {
    const auto encoded = value.dump();
    return RunContext::DataPayload(encoded.begin(), encoded.end());
}

Result<std::vector<std::string>> split_field_path(std::string_view path) {
    std::vector<std::string> segments;
    if (path.empty()) return Result<std::vector<std::string>>::Ok(std::move(segments));
    std::size_t start = 0;
    while (start <= path.size()) {
        const auto end = path.find('.', start);
        const auto length = end == std::string_view::npos ? path.size() - start : end - start;
        if (length == 0U || segments.size() >= 64U) {
            return Result<std::vector<std::string>>::Error(
                language_error(ErrorCode::kInvalidArgument,
                               "composite public binding field path is empty or too deep"));
        }
        auto segment = std::string(path.substr(start, length));
        if (segment.find('\0') != std::string::npos) {
            return Result<std::vector<std::string>>::Error(language_error(
                ErrorCode::kInvalidArgument, "composite public binding field path contains NUL"));
        }
        segments.push_back(std::move(segment));
        if (end == std::string_view::npos) break;
        start = end + 1U;
    }
    return Result<std::vector<std::string>>::Ok(std::move(segments));
}

Result<RunContext::DataPayload> extract_bound_field(const RunContext::DataPayload& payload,
                                                    std::string_view field_path) {
    if (field_path.empty()) return Result<RunContext::DataPayload>::Ok(payload);
    auto segments = split_field_path(field_path);
    if (segments.is_error()) {
        return Result<RunContext::DataPayload>::Error(segments.status());
    }
    try {
        const nlohmann::json root =
            nlohmann::json::parse(std::string(payload.begin(), payload.end()));
        const nlohmann::json* current = &root;
        for (const auto& segment : segments.value()) {
            if (!current->is_object() || !current->contains(segment)) {
                return Result<RunContext::DataPayload>::Error(language_error(
                    ErrorCode::kFieldMissing, "composite output binding field is missing"));
            }
            current = &current->at(segment);
        }
        const auto encoded = current->dump();
        return Result<RunContext::DataPayload>::Ok(
            RunContext::DataPayload(encoded.begin(), encoded.end()));
    } catch (const nlohmann::json::exception&) {
        return Result<RunContext::DataPayload>::Error(language_error(
            ErrorCode::kJsonSyntax, "composite output binding requires valid JSON payload"));
    }
}

Result<RunContext::DataPayload> materialize_bound_input(
    const compiler::CompiledCallable& callable, std::string_view internal_node_id,
    std::string_view internal_pin_id,
    const std::map<std::string, RunContext::DataPayload>& inputs) {
    std::vector<const compiler::CompiledCallablePortBinding*> bindings;
    for (const auto& binding : callable.public_bindings) {
        if (binding.direction == blueprint::PinDirection::kInput &&
            binding.kind == blueprint::PinKind::kData &&
            binding.internal_node_id == internal_node_id &&
            binding.internal_pin_id == internal_pin_id) {
            bindings.push_back(&binding);
        }
    }
    if (bindings.empty()) {
        const auto direct = inputs.find(std::string(internal_pin_id));
        return direct == inputs.end()
                   ? Result<RunContext::DataPayload>::Error(language_error(
                         ErrorCode::kFieldMissing, "callable input was not provided"))
                   : Result<RunContext::DataPayload>::Ok(direct->second);
    }
    if (bindings.size() == 1U && bindings.front()->field_path.empty()) {
        const auto value = inputs.find(bindings.front()->public_pin_id);
        return value == inputs.end()
                   ? Result<RunContext::DataPayload>::Error(language_error(
                         ErrorCode::kFieldMissing, "composite public input was not provided"))
                   : Result<RunContext::DataPayload>::Ok(value->second);
    }

    nlohmann::json materialized = nlohmann::json::object();
    for (const auto* binding : bindings) {
        const auto value = inputs.find(binding->public_pin_id);
        if (value == inputs.end()) {
            return Result<RunContext::DataPayload>::Error(language_error(
                ErrorCode::kFieldMissing, "composite public input field was not provided"));
        }
        auto segments = split_field_path(binding->field_path);
        if (segments.is_error() || segments.value().empty()) {
            return Result<RunContext::DataPayload>::Error(
                segments.is_error()
                    ? segments.status()
                    : language_error(ErrorCode::kInvalidArgument,
                                     "multiple composite bindings require field paths"));
        }
        nlohmann::json field_value;
        try {
            field_value =
                nlohmann::json::parse(std::string(value->second.begin(), value->second.end()));
        } catch (const nlohmann::json::exception&) {
            return Result<RunContext::DataPayload>::Error(language_error(
                ErrorCode::kJsonSyntax, "composite public input field must contain valid JSON"));
        }
        nlohmann::json* current = &materialized;
        for (std::size_t index = 0; index + 1U < segments.value().size(); ++index) {
            auto& next = (*current)[segments.value()[index]];
            if (next.is_null()) next = nlohmann::json::object();
            if (!next.is_object()) {
                return Result<RunContext::DataPayload>::Error(
                    language_error(ErrorCode::kTypeMismatch,
                                   "composite input binding crosses a non-object JSON value"));
            }
            current = &next;
        }
        (*current)[segments.value().back()] = std::move(field_value);
    }
    const auto encoded = materialized.dump();
    return Result<RunContext::DataPayload>::Ok(
        RunContext::DataPayload(encoded.begin(), encoded.end()));
}

const compiler::PlanPinContract* find_callable_pin(const compiler::ExecutionPlan& plan,
                                                   std::string_view node_id,
                                                   std::string_view pin_id) {
    const auto node = std::find_if(plan.nodes.begin(), plan.nodes.end(),
                                   [&](const auto& value) { return value.node_id == node_id; });
    if (node == plan.nodes.end()) return nullptr;
    const auto find_in = [&](const auto& pins) {
        const auto found = std::find_if(pins.begin(), pins.end(), [&](const auto& pin) {
            return pin.pin_id == pin_id && pin.kind == blueprint::PinKind::kData;
        });
        return found == pins.end() ? nullptr : &*found;
    };
    if (const auto* input = find_in(node->inputs); input != nullptr) return input;
    return find_in(node->outputs);
}

Result<RunContext::DataPayload> find_scoped_payload(const RunContext& context,
                                                    const compiler::ExecutionPlan& plan,
                                                    std::string_view node_id,
                                                    std::string_view pin_id) {
    const auto* pin = find_callable_pin(plan, node_id, pin_id);
    if (pin == nullptr) {
        return Result<RunContext::DataPayload>::Error(language_error(
            ErrorCode::kFieldMissing, "composite output binding targets a missing data pin"));
    }
    if (context.has_data(std::string(node_id), std::string(pin_id), pin->schema_id, pin->type_id)) {
        return Result<RunContext::DataPayload>::Ok(context.get_data(
            std::string(node_id), std::string(pin_id), pin->schema_id, pin->type_id));
    }

    const std::string suffix = std::string(1, '\x1f') + std::string(node_id) + '\x1f' +
                               std::string(pin_id) + '\x1f' + pin->schema_id + '\x1f' +
                               pin->type_id;
    std::optional<RunContext::DataPayload> value;
    for (const auto& [key, payload] : context.checkpoint_data()) {
        if (key.size() < suffix.size() ||
            key.compare(key.size() - suffix.size(), suffix.size(), suffix) != 0) {
            continue;
        }
        if (value.has_value()) {
            return Result<RunContext::DataPayload>::Error(
                language_error(ErrorCode::kSchemaViolation,
                               "composite output binding resolves to multiple execution contexts"));
        }
        value = payload;
    }
    if (!value.has_value()) {
        return Result<RunContext::DataPayload>::Error(
            language_error(ErrorCode::kFieldMissing, "composite output binding was not produced"));
    }
    return Result<RunContext::DataPayload>::Ok(std::move(*value));
}

class DebugFrameGuard {
public:
    DebugFrameGuard(std::shared_ptr<debug::DebugController> controller, debug::DebugCallFrame frame)
        : controller_(std::move(controller)),
          frame_id_(frame.frame_id),
          asset_id_(frame.asset_id),
          call_site_path_(frame.call_site_path) {
        if (controller_) controller_->push_call_frame(std::move(frame));
    }
    ~DebugFrameGuard() {
        if (!controller_) return;
        debug::DebugBoundary boundary;
        boundary.kind = debug::DebugBoundaryKind::kCallableReturn;
        boundary.asset_id = asset_id_;
        boundary.call_site_path = call_site_path_;
        (void)controller_->on_boundary(boundary);
        controller_->pop_call_frame(frame_id_);
    }

private:
    std::shared_ptr<debug::DebugController> controller_;
    std::string frame_id_;
    std::string asset_id_;
    std::string call_site_path_;
};

class DebugNodeGuard {
public:
    DebugNodeGuard(std::shared_ptr<debug::DebugController> controller,
                   debug::DebugBoundary boundary, compiler::PlanNode node, RunContext& context)
        : controller_(std::move(controller)),
          boundary_(std::move(boundary)),
          node_(std::move(node)),
          context_(context) {}
    ~DebugNodeGuard() {
        if (!controller_) return;
        boundary_.kind = debug::DebugBoundaryKind::kAfterNode;
        (void)debug::capture_node_watches(node_, debug::DebugBoundaryKind::kAfterNode, context_,
                                          *controller_);
        (void)controller_->on_boundary(boundary_);
    }

private:
    std::shared_ptr<debug::DebugController> controller_;
    debug::DebugBoundary boundary_;
    compiler::PlanNode node_;
    RunContext& context_;
};

Status capture_state_watches(const compiler::CompiledCallable& callable,
                             const compiler::PlanNode& node, std::string_view run_id,
                             std::string_view call_site_path,
                             const std::map<std::string, RunContext::DataPayload>& pending,
                             const LanguageStateStore& store, debug::DebugController& controller) {
    auto values = controller.watch_values();
    const auto config = controller.config();
    for (const auto& watch : config.watches) {
        if (watch.kind != debug::DebugWatchKind::kStateCell ||
            watch.state_id != node.language.state_id)
            continue;
        const auto* cell = find_state_cell(callable, watch.state_id);
        if (cell == nullptr)
            return language_error(ErrorCode::kFieldMissing,
                                  "state watch references an undeclared cell");
        const auto address = state_address(run_id, call_site_path, watch.state_id);
        const auto pending_value = pending.find(address);
        auto bytes = pending_value != pending.end()
                         ? std::optional<RunContext::DataPayload>(pending_value->second)
                         : store.read(address);
        if (!bytes) bytes = encode_state_default(cell->default_value);
        hashing::HashBuilder digest;
        digest.update(bytes->data(), bytes->size());
        debug::DebugWatchValue value;
        value.watch_id = watch.watch_id;
        value.schema_id = cell->schema_id;
        value.type_id = cell->type_id;
        value.bytes = bytes->size();
        value.digest = digest.finalize().to_hex();
        value.truncated = bytes->size() > config.max_watch_preview_bytes;
        value.preview.assign(bytes->begin(),
                             bytes->begin() + static_cast<std::ptrdiff_t>(std::min(
                                                  bytes->size(), config.max_watch_preview_bytes)));
        value.pending = pending_value != pending.end();
        values.push_back(std::move(value));
    }
    controller.set_watch_values(std::move(values));
    return Status::Ok();
}

Result<cache::CacheKey> pure_cache_key(
    const compiler::LanguageProgram& program, const compiler::CompiledCallable& callable,
    std::string_view call_site, const std::map<std::string, RunContext::DataPayload>& inputs) {
    cache::FingerprintBuilder builder;
    builder.feed_param("language.program_digest", program.digest);
    builder.feed_param("language.callable_asset", callable.asset_id);
    builder.feed_param("language.callable_digest", callable.asset_digest);
    builder.feed_param("language.call_site", std::string(call_site));
    for (const auto& [name, bytes] : inputs) {
        hashing::HashBuilder payload;
        payload.update(bytes.data(), bytes.size());
        builder.feed_param("input." + name, payload.finalize().to_hex());
    }
    auto fingerprint = builder.finalize_checked();
    if (!fingerprint.ok()) return Result<cache::CacheKey>::Error(fingerprint.status());
    cache::CacheKey key;
    key.fingerprint = fingerprint.value().digest;
    key.node_name = "language." + callable.asset_id;
    key.plugin_version = std::to_string(callable.signature.version);
    return Result<cache::CacheKey>::Ok(std::move(key));
}

cache::CacheEntry pure_cache_entry(const LanguageInvocationResult& result) {
    nlohmann::json outputs = result.outputs;
    const auto body = outputs.dump();
    cache::CacheEntry entry;
    entry.data.assign(body.begin(), body.end());
    entry.content_type = "application/vnd.openocean.blueprint-callable+json";
    entry.producer = "BlueprintLanguageRuntime";
    return entry;
}

Result<std::map<std::string, RunContext::DataPayload>> decode_pure_cache(
    const cache::CacheEntry& entry) {
    try {
        const std::string body(entry.data.begin(), entry.data.end());
        return Result<std::map<std::string, RunContext::DataPayload>>::Ok(
            nlohmann::json::parse(body).get<std::map<std::string, RunContext::DataPayload>>());
    } catch (const std::exception&) {
        return Result<std::map<std::string, RunContext::DataPayload>>::Error(
            ErrorCode::kCacheCorrupt, "pure callable cache payload is malformed");
    }
}

}  // namespace

bool LanguageStateStore::contains(std::string_view address) const {
    std::lock_guard lock(mutex_);
    return values_.contains(std::string(address));
}

std::optional<RunContext::DataPayload> LanguageStateStore::read(std::string_view address) const {
    std::lock_guard lock(mutex_);
    const auto found = values_.find(std::string(address));
    return found == values_.end() ? std::nullopt
                                  : std::optional<RunContext::DataPayload>(found->second);
}

Status LanguageStateStore::commit(const std::map<std::string, RunContext::DataPayload>& writes,
                                  std::size_t run_budget) {
    std::lock_guard lock(mutex_);
    auto candidate = values_;
    for (const auto& [address, value] : writes) candidate[address] = value;
    std::size_t bytes = 0;
    for (const auto& [address, value] : candidate) {
        if (address.empty() || address.find('\0') != std::string::npos ||
            value.size() > std::size_t{1024} * 1024U ||
            bytes > run_budget - std::min(run_budget, value.size())) {
            return language_error(ErrorCode::kResourceExhausted,
                                  "language state exceeds identity or byte budget");
        }
        bytes += value.size();
    }
    values_ = std::move(candidate);
    return Status::Ok();
}

std::string LanguageStateStore::digest() const {
    std::lock_guard lock(mutex_);
    hashing::HashBuilder digest;
    for (const auto& [address, value] : values_) {
        digest.update(address);
        digest.update(value.data(), value.size());
    }
    return digest.finalize().to_hex();
}

std::map<std::string, RunContext::DataPayload> LanguageStateStore::snapshot() const {
    std::lock_guard lock(mutex_);
    return values_;
}

Status LanguageStateStore::restore(std::map<std::string, RunContext::DataPayload> values,
                                   std::size_t run_budget) {
    LanguageStateStore candidate;
    auto status = candidate.commit(values, run_budget);
    if (!status.ok()) return status;
    std::lock_guard lock(mutex_);
    values_ = std::move(values);
    return Status::Ok();
}

std::shared_ptr<std::mutex> LanguageStateStore::mutex_for_instance(const std::string& address) {
    std::lock_guard lock(mutex_);
    // Keep idle run identities from accumulating after drain.
    for (auto found = instance_mutexes_.begin(); found != instance_mutexes_.end();) {
        if (found->second.expired())
            found = instance_mutexes_.erase(found);
        else
            ++found;
    }
    auto& weak = instance_mutexes_[address];
    auto instance = weak.lock();
    if (!instance) {
        instance = std::make_shared<std::mutex>();
        weak = instance;
    }
    return instance;
}

std::unique_ptr<BlueprintLanguageRuntime> BlueprintLanguageRuntime::make_invocation_runtime()
    const {
    return std::make_unique<BlueprintLanguageRuntime>(program_, executors_, adapters_,
                                                      state_store_);
}

BlueprintLanguageRuntime::BlueprintLanguageRuntime(const compiler::LanguageProgram& program,
                                                   const NodeExecutorRegistry& executors,
                                                   const ContractAdapterExecutorRegistry* adapters,
                                                   LanguageStateStore& state_store)
    : program_(program), executors_(executors), adapters_(adapters), state_store_(state_store) {}

LanguageSourceLocation BlueprintLanguageRuntime::failure_location() const {
    std::lock_guard<std::recursive_mutex> lock(invoke_mutex_);
    return source_location_;
}

Result<LanguageInvocationResult> BlueprintLanguageRuntime::invoke(
    std::string_view callable_asset_id, std::string call_site_path,
    std::map<std::string, RunContext::DataPayload> inputs, RunContext& context,
    LanguageSourceLocation* error_location) {
    std::lock_guard<std::recursive_mutex> lock(invoke_mutex_);
    struct ErrorLocationScope {
        LanguageSourceLocation* output;
        const LanguageSourceLocation& failure;
        const LanguageSourceLocation& current;
        const bool& recorded;
        ~ErrorLocationScope() {
            if (output != nullptr) *output = recorded ? failure : current;
        }
    } error_scope{error_location, source_location_, current_location_, failure_recorded_};
    const bool outermost = invoke_depth_++ == 0;
    struct InvocationScope {
        std::size_t& depth;
        ~InvocationScope() { --depth; }
    } invocation_scope{invoke_depth_};
    if (outermost) {
        failure_recorded_ = false;
        source_location_ = {};
        current_location_ = {std::string(callable_asset_id), call_site_path, {}, {}};
        if (!resume_checkpoint_) pending_state_.clear();
        transaction_nodes_.clear();
        transaction_frame_sources_.clear();
    } else if (!active_instance_paths_.empty()) {
        const auto prefix = active_frame_ids_.back() + "::";
        const auto separator = call_site_path.find(prefix);
        if (separator != std::string::npos)
            call_site_path = active_instance_paths_.back() + "/" +
                             call_site_path.substr(separator + prefix.size());
    }
    const auto instance_mutex =
        outermost && !resume_checkpoint_
            ? state_store_.mutex_for_instance(state_address(
                  context.run_id(), std::to_string(call_site_path.size()) + ":" + call_site_path,
                  "instance"))
            : nullptr;
    std::unique_lock<std::mutex> instance_lock;
    if (instance_mutex) instance_lock = std::unique_lock<std::mutex>(*instance_mutex);
    if (context.cancellation_token().is_cancelled())
        return Result<LanguageInvocationResult>::Error(language_error(
            ErrorCode::kCancelled, "callable invocation cancelled before execution"));
    if (std::find(active_asset_ids_.begin(), active_asset_ids_.end(), callable_asset_id) !=
        active_asset_ids_.end())
        return Result<LanguageInvocationResult>::Error(language_error(
            ErrorCode::kCycleDetected, "recursive compiled callable invocation is forbidden"));
    const auto* callable = find_callable(program_, callable_asset_id);
    if (callable == nullptr)
        return Result<LanguageInvocationResult>::Error(
            language_error(ErrorCode::kMissingDependency, "compiled callable is missing"));
    std::optional<cache::CacheKey> key;
    if (!resume_checkpoint_ && callable->signature.kind == blueprint::CallableKind::kPureFunction &&
        context.cache_store() != nullptr) {
        auto built = pure_cache_key(program_, *callable, call_site_path, inputs);
        if (built.ok()) {
            key = built.value();
            auto cached = context.cache_store()->get(*key);
            if (cached.ok()) {
                auto outputs = decode_pure_cache(cached.value());
                if (outputs.ok()) {
                    LanguageInvocationResult hit;
                    hit.frame_id = call_site_path + "#" +
                                   std::to_string(invocation_counters_[state_address(
                                       context.run_id(), call_site_path, "invocation")]++);
                    hit.outputs = std::move(outputs).value();
                    hit.state_digest = state_store_.digest();
                    return Result<LanguageInvocationResult>::Ok(std::move(hit));
                }
            }
        }
    }
    struct PayloadRollback {
        RunContext& context;
        std::vector<std::string>& nodes;
        std::size_t begin;
        bool committed = false;
        ~PayloadRollback() {
            if (committed) return;
            context.erase_node_data(std::vector<std::string>(
                nodes.begin() + static_cast<std::ptrdiff_t>(begin), nodes.end()));
            nodes.resize(begin);
        }
    } payload_rollback{context, transaction_nodes_, transaction_nodes_.size()};
    const auto state_before = pending_state_;
    auto result = invoke_frame(callable_asset_id, std::move(call_site_path), std::move(inputs),
                               context, pending_state_, active_asset_ids_.size());
    if (result.ok() && context.cancellation_token().is_cancelled())
        result = Result<LanguageInvocationResult>::Error(
            language_error(ErrorCode::kCancelled, "callable invocation cancelled before commit"));
    if (result.ok() && result.value().paused) {
        pending_state_ = state_before;
        return result;
    }
    if (!result.ok()) {
        if (!failure_recorded_) source_location_ = current_location_;
        pending_state_ = state_before;
        if (result.status().field_path().empty()) {
            const auto status = result.status();
            result = Result<LanguageInvocationResult>::Error(Status::Error(
                status.code(), status.message(), status.location(), diagnostic_node_,
                status.pin_id(), diagnostic_call_path_,
                "Inspect the nested callable and its declared input/output and state contracts."));
        }
        if (auto controller = context.debug_controller()) {
            debug::DebugBoundary boundary;
            boundary.kind = debug::DebugBoundaryKind::kStateRollback;
            (void)controller->on_boundary(boundary);
        }
        return result;
    }
    if (!outermost) {
        payload_rollback.committed = true;
        return result;
    }
    auto committed = state_store_.commit(pending_state_);
    if (!committed.ok()) {
        pending_state_ = state_before;
        return Result<LanguageInvocationResult>::Error(committed);
    }
    payload_rollback.committed = true;
    if (auto controller = context.debug_controller()) {
        debug::DebugBoundary boundary;
        boundary.kind = debug::DebugBoundaryKind::kStateCommit;
        (void)controller->on_boundary(boundary);
    }
    result.value().state_digest = state_store_.digest();
    if (key.has_value() && context.cache_store() != nullptr &&
        !result.value().completed_with_recovery) {
        auto status = context.cache_store()->put(*key, pure_cache_entry(result.value()));
        if (!status.ok())
            context.diagnostic_sink().emit(
                diagnostics::Diagnostic::from_status(status, context.run_id()));
    }
    return result;
}

Result<LanguageInvocationResult> BlueprintLanguageRuntime::resume(
    std::string_view checkpoint_json, RunContext& context, LanguageSourceLocation* error_location) {
    std::lock_guard<std::recursive_mutex> lock(invoke_mutex_);
    if (invoke_depth_ != 0 || !active_asset_ids_.empty())
        return Result<LanguageInvocationResult>::Error(language_error(
            ErrorCode::kInvalidArgument, "resume requires an idle language interpreter"));
    if (error_location != nullptr) *error_location = {};
    auto parsed = parse_language_checkpoint(checkpoint_json);
    if (!parsed.ok()) return Result<LanguageInvocationResult>::Error(parsed.status());
    auto checkpoint = std::move(parsed).value();
    if (error_location != nullptr)
        *error_location = {
            checkpoint.frames.front().asset_id, checkpoint.frames.front().call_site_path, {}, {}};
    if (checkpoint.program_identity != language_program_identity(program_) ||
        checkpoint.program_digest != program_.digest)
        return Result<LanguageInvocationResult>::Error(language_error(
            ErrorCode::kPluginVersionMismatch,
            "checkpoint callable program identity differs from the frozen runtime program"));
    const auto root_instance = checkpoint.frames.front().instance_key;
    auto owned_state = [&](const auto& values) {
        return std::all_of(values.begin(), values.end(), [&](const auto& entry) {
            return address_belongs_to_instance(entry.first, checkpoint.source_run_id,
                                               root_instance);
        });
    };
    if (!owned_state(checkpoint.pending_state) || !owned_state(checkpoint.committed_state))
        return Result<LanguageInvocationResult>::Error(
            language_error(ErrorCode::kSchemaViolation,
                           "checkpoint contains state outside its owned instance tree"));
    for (const auto& frame : checkpoint.frames) {
        if (std::any_of(frame.previous_state.begin(), frame.previous_state.end(),
                        [&](const auto& entry) {
                            return !address_belongs_to_instance(
                                entry.first, checkpoint.source_run_id, frame.instance_key);
                        }) ||
            std::any_of(frame.absent_state.begin(), frame.absent_state.end(), [&](const auto& key) {
                return !address_belongs_to_instance(key, checkpoint.source_run_id,
                                                    frame.instance_key);
            }))
            return Result<LanguageInvocationResult>::Error(language_error(
                ErrorCode::kSchemaViolation,
                "checkpoint rollback journal contains state outside its instance tree"));
    }
    const auto old_prefix =
        std::to_string(checkpoint.source_run_id.size()) + ":" + checkpoint.source_run_id + "/";
    const auto new_prefix = std::to_string(context.run_id().size()) + ":" + context.run_id() + "/";
    auto remap = [&](auto& values) -> Status {
        auto mapped = values;
        mapped.clear();
        for (const auto& [key, value] : values) {
            if (!key.starts_with(old_prefix))
                return language_error(ErrorCode::kSchemaViolation,
                                      "checkpoint contains state owned by a different run");
            mapped.emplace(new_prefix + key.substr(old_prefix.size()), value);
        }
        values = std::move(mapped);
        return Status::Ok();
    };
    for (auto* values : {&checkpoint.pending_state, &checkpoint.committed_state}) {
        const auto status = remap(*values);
        if (!status.ok()) return Result<LanguageInvocationResult>::Error(status);
    }
    for (auto& frame : checkpoint.frames) {
        auto status = remap(frame.previous_state);
        if (!status.ok()) return Result<LanguageInvocationResult>::Error(status);
        for (auto& key : frame.absent_state) {
            if (!key.starts_with(old_prefix))
                return Result<LanguageInvocationResult>::Error(language_error(
                    ErrorCode::kSchemaViolation,
                    "checkpoint rollback journal contains state owned by a different run"));
            key.replace(0, old_prefix.size(), new_prefix);
        }
    }
    const auto counter_status = remap(checkpoint.invocation_counters);
    if (!counter_status.ok()) return Result<LanguageInvocationResult>::Error(counter_status);
    pending_state_ = checkpoint.pending_state;
    const auto root_id = checkpoint.frames.front().asset_id;
    const auto root_path = checkpoint.frames.front().call_site_path;
    const auto& root_source_path = checkpoint.frames.front().call_site_path;
    std::set<std::string> verified_nodes;
    for (const auto& [frame_id, source] : checkpoint.owned_frame_sources) {
        const auto* callable = find_callable(program_, source.first);
        if (callable == nullptr || !matches_frame_identifier(frame_id, source.second) ||
            (source.second != root_source_path &&
             !source.second.starts_with(root_source_path + "/")))
            return Result<LanguageInvocationResult>::Error(language_error(
                ErrorCode::kCacheCorrupt,
                "checkpoint frame source is outside its frozen callable instance tree"));
        for (const auto& node : callable->nodes)
            verified_nodes.insert(frame_id + "::" + node.node_id);
    }
    if (verified_nodes !=
        std::set<std::string>(checkpoint.owned_node_ids.begin(), checkpoint.owned_node_ids.end()))
        return Result<LanguageInvocationResult>::Error(
            language_error(ErrorCode::kCacheCorrupt,
                           "checkpoint owned node ledger does not match its frozen frame sources"));
    const auto owned_nodes = checkpoint.owned_node_ids;
    const auto instance_mutex = state_store_.mutex_for_instance(state_address(
        context.run_id(), std::to_string(root_path.size()) + ":" + root_path, "instance"));
    std::unique_lock<std::mutex> instance_lock(*instance_mutex);
    resume_checkpoint_ = std::move(checkpoint);
    const auto prior_data = context.checkpoint_node_data(owned_nodes);
    auto result = invoke(root_id, root_path, {}, context, error_location);
    resume_checkpoint_.reset();
    if (!result.ok()) (void)context.restore_node_checkpoint_data(owned_nodes, prior_data);
    return result;
}

Result<LanguageInvocationResult> BlueprintLanguageRuntime::invoke_frame(
    std::string_view initial_callable_id, std::string initial_path,
    std::map<std::string, RunContext::DataPayload> initial_inputs, RunContext& context,
    std::map<std::string, RunContext::DataPayload>& pending_state, std::size_t depth) {
    (void)depth;
    struct Frame {
        const compiler::CompiledCallable* callable = nullptr;
        std::string path;
        std::string frame_id;
        std::string state_path;
        std::map<std::string, RunContext::DataPayload> inputs;
        compiler::ExecutionPlan local;
        LanguageInvocationResult output;
        std::size_t next_node = 0;
        bool finished = false;
        const compiler::PlanNode* waiting_call = nullptr;
        std::unique_ptr<DebugFrameGuard> debug_frame;
        std::unique_ptr<DebugNodeGuard> pending_debug_node;
        std::vector<std::string>* active_assets = nullptr;
        std::vector<std::string>* instance_paths = nullptr;
        std::vector<std::string>* frame_ids = nullptr;
        std::vector<std::string>* instance_keys = nullptr;
        std::string hybrid_checkpoint_json;
        std::optional<HybridCallCompletion> hybrid_completion;
        std::optional<std::chrono::steady_clock::time_point> hybrid_wait_started;
        std::size_t owned_node_begin = 0;
        std::map<std::string, RunContext::DataPayload> previous_state;
        std::set<std::string> absent_state;
        RunContext* binding_context = nullptr;
        std::vector<std::string> bound_node_ids;
        ~Frame() {
            if (binding_context != nullptr) {
                binding_context->erase_data_input_bindings(bound_node_ids);
                binding_context->erase_fixed_node_payloads(bound_node_ids);
            }
            if (active_assets == nullptr) return;
            const auto found =
                std::find(active_assets->begin(), active_assets->end(), callable->asset_id);
            if (found != active_assets->end()) {
                const auto offset = std::distance(active_assets->begin(), found);
                instance_paths->erase(instance_paths->begin() + offset);
                frame_ids->erase(frame_ids->begin() + offset);
                instance_keys->erase(instance_keys->begin() + offset);
                active_assets->erase(found);
            }
        }
    };
    const auto make_frame = [&](std::string_view callable_asset_id, std::string call_site_path,
                                std::map<std::string, RunContext::DataPayload> inputs,
                                const LanguageFrameCheckpoint* restored =
                                    nullptr) -> Result<std::unique_ptr<Frame>> {
        current_location_ = {std::string(callable_asset_id), call_site_path, {}, {}};
        diagnostic_call_path_ = "calls/" + call_site_path;
        diagnostic_node_.clear();
        if (active_asset_ids_.size() >= 64)
            return Result<std::unique_ptr<Frame>>::Error(
                language_error(ErrorCode::kResourceExhausted, "language call depth exceeds 64"));
        const auto* callable = find_callable(program_, callable_asset_id);
        if (callable == nullptr)
            return Result<std::unique_ptr<Frame>>::Error(
                language_error(ErrorCode::kMissingDependency, "compiled callable is missing"));
        if (callable->signature.kind == blueprint::CallableKind::kPureFunction &&
            (!callable->state_cells.empty() ||
             std::any_of(callable->nodes.begin(), callable->nodes.end(), [](const auto& node) {
                 return node.execution.stateful || !node.execution.deterministic ||
                        node.language.kind == blueprint::LanguageNodeKind::kStateWrite ||
                        node.language.kind == blueprint::LanguageNodeKind::kStateRead ||
                        node.language.kind == blueprint::LanguageNodeKind::kEventEmit;
             })))
            return Result<std::unique_ptr<Frame>>::Error(
                language_error(ErrorCode::kSchemaViolation,
                               "pure callable contains stateful or nondeterministic execution"));
        if (!active_asset_ids_.empty()) {
            const auto* parent = find_callable(program_, active_asset_ids_.back());
            if (parent != nullptr &&
                parent->signature.kind == blueprint::CallableKind::kPureFunction &&
                callable->signature.kind != blueprint::CallableKind::kPureFunction)
                return Result<std::unique_ptr<Frame>>::Error(language_error(
                    ErrorCode::kSchemaViolation, "pure callable cannot invoke an effectful child"));
        }
        if (callable->max_call_depth == 0U ||
            active_asset_ids_.size() >= callable->max_call_depth) {
            return Result<std::unique_ptr<Frame>>::Error(language_error(
                ErrorCode::kResourceExhausted, "composite call depth exceeds the package limit"));
        }
        if (std::find(active_asset_ids_.begin(), active_asset_ids_.end(), callable->asset_id) !=
            active_asset_ids_.end()) {
            return Result<std::unique_ptr<Frame>>::Error(language_error(
                ErrorCode::kCycleDetected, "recursive compiled callable invocation is forbidden"));
        }
        if (callable->execution_model != blueprint::GraphExecutionModel::kHybridToken) {
            std::set<std::string> ordered(callable->topological_order.begin(),
                                          callable->topological_order.end());
            if (ordered.size() != callable->nodes.size() ||
                ordered.size() != callable->topological_order.size() ||
                std::any_of(callable->nodes.begin(), callable->nodes.end(),
                            [&](const auto& node) { return !ordered.contains(node.node_id); }))
                return Result<std::unique_ptr<Frame>>::Error(language_error(
                    ErrorCode::kCacheCorrupt,
                    "callable topological order must contain every node exactly once"));
        }
        const auto frame_id =
            restored != nullptr
                ? restored->frame_id
                : frame_identifier(call_site_path,
                                   invocation_counters_[state_address(
                                       context.run_id(), call_site_path, "invocation")]++);
        auto debug_controller = context.debug_controller();
        auto frame_guard = std::make_unique<DebugFrameGuard>(
            debug_controller, debug::DebugCallFrame{.frame_id = frame_id,
                                                    .asset_id = callable->asset_id,
                                                    .asset_digest = callable->asset_digest,
                                                    .call_site_path = call_site_path,
                                                    .current_node_id = {}});
        if (debug_controller) {
            debug::DebugBoundary boundary;
            boundary.kind = debug::DebugBoundaryKind::kCallableEnter;
            boundary.asset_id = callable->asset_id;
            boundary.call_site_path = call_site_path;
            const auto status = debug_controller->on_boundary(boundary);
            if (!status.ok()) return Result<std::unique_ptr<Frame>>::Error(status);
        }

        compiler::ExecutionPlan local;
        local.id = "language." + callable->asset_id;
        local.graph_id = callable->asset_id;
        local.version = callable->execution_model == blueprint::GraphExecutionModel::kHybridToken
                            ? (callable->control_flow.outcome_routes.empty() ? 4U : 5U)
                            : 3U;
        local.context_schema_version =
            callable->execution_model == blueprint::GraphExecutionModel::kHybridToken ? 1U : 0U;
        local.execution_model = callable->execution_model;
        local.nodes = callable->nodes;
        local.edges = callable->edges;
        local.topological_order = callable->topological_order;
        local.control_flow = callable->control_flow;
        const auto owned_node_begin = transaction_nodes_.size();
        const auto frame_prefix = frame_id + "::";
        for (auto& node : local.nodes) {
            node.node_id.insert(0, frame_prefix);
            transaction_nodes_.push_back(node.node_id);
        }
        for (auto& edge : local.edges) {
            edge.from_node_id.insert(0, frame_prefix);
            edge.to_node_id.insert(0, frame_prefix);
        }
        for (auto& id : local.topological_order) id.insert(0, frame_prefix);
        if (!local.control_flow.entry_node_id.empty()) {
            local.control_flow.entry_node_id.insert(0, frame_prefix);
        }
        for (auto& successor : local.control_flow.successors) {
            successor.source_node_id.insert(0, frame_prefix);
            successor.target_node_id.insert(0, frame_prefix);
        }
        for (auto& route : local.control_flow.outcome_routes) {
            route.source_node_id.insert(0, frame_prefix);
            if (!route.target_node_id.empty()) route.target_node_id.insert(0, frame_prefix);
        }
        for (auto& loop : local.control_flow.loops) {
            loop.node_id.insert(0, frame_prefix);
        }

        for (const auto& [node_id, payload] : callable->node_payloads) {
            const auto local_node_id = frame_prefix + node_id;
            const auto node =
                std::find_if(local.nodes.begin(), local.nodes.end(),
                             [&](const auto& item) { return item.node_id == local_node_id; });
            if (node == local.nodes.end()) {
                return Result<std::unique_ptr<Frame>>::Error(
                    language_error(ErrorCode::kCacheCorrupt,
                                   "compiled callable payload references a missing node"));
            }
            std::string text;
            try {
                text = payload.dump();
            } catch (const nlohmann::json::exception&) {
                return Result<std::unique_ptr<Frame>>::Error(
                    language_error(ErrorCode::kJsonSyntax,
                                   "compiled callable fixed payload cannot be serialized"));
            }
            const RunContext::DataPayload bytes(text.begin(), text.end());
            context.set_fixed_node_payload(local_node_id, bytes);
            if (restored != nullptr) continue;
            std::size_t seeded = 0;
            for (const auto& pin : node->inputs) {
                if (pin.kind != blueprint::PinKind::kData) continue;
                context.put_data(node->node_id, pin.pin_id, pin.schema_id, pin.type_id, bytes);
                ++seeded;
            }
            if (seeded != 0U) {
                context.merge_node_provenance_attributes(
                    node->node_id, {
                                       {"blueprint.fixed_input.seeded", "true"},
                                       {"blueprint.fixed_input.pin_count", std::to_string(seeded)},
                                   });
            }
        }

        auto frame = std::make_unique<Frame>();
        frame->callable = callable;
        frame->owned_node_begin = owned_node_begin;
        frame->state_path =
            instance_key(call_site_path, active_instance_paths_, active_instance_keys_);
        frame->path = std::move(call_site_path);
        frame->frame_id = frame_id;
        frame->inputs = std::move(inputs);
        frame->local = std::move(local);
        frame->output.frame_id = frame_id;
        for (const auto& node : frame->local.nodes) {
            context.merge_node_provenance_attributes(
                node.node_id,
                {
                    {"language.frame_id", frame_id},
                    {"language.parent_frame_id",
                     active_frame_ids_.empty() ? std::string{} : active_frame_ids_.back()},
                    {"language.instance_path", frame->state_path},
                    {"language.call_site_path", frame->path},
                    {"language.asset_id", callable->asset_id},
                    {"language.asset_digest", callable->asset_digest},
                    {"language.source_node_id", node.node_id.substr(frame_id.size() + 2)},
                });
        }
        if (restored != nullptr) {
            if (restored->asset_digest != callable->asset_digest ||
                restored->instance_key != frame->state_path ||
                !matches_frame_identifier(frame_id, frame->path) ||
                restored->next_node > frame->local.topological_order.size())
                return Result<std::unique_ptr<Frame>>::Error(language_error(
                    ErrorCode::kCacheCorrupt,
                    "checkpoint callable source, frame identity or continuation is invalid"));
            frame->owned_node_begin = static_cast<std::size_t>(restored->owned_node_begin);
            frame->previous_state = restored->previous_state;
            frame->absent_state.insert(restored->absent_state.begin(),
                                       restored->absent_state.end());
            frame->next_node = static_cast<std::size_t>(restored->next_node);
            frame->finished = restored->finished;
            frame->output.completed_with_recovery = restored->completed_with_recovery;
            frame->output.outputs = restored->outputs;
            frame->hybrid_checkpoint_json = restored->hybrid_checkpoint_json;
            if (!frame->hybrid_checkpoint_json.empty())
                frame->hybrid_wait_started = std::chrono::steady_clock::now();
            if (!restored->waiting_node_id.empty()) {
                const auto found = std::find_if(
                    frame->local.nodes.begin(), frame->local.nodes.end(),
                    [&](const auto& node) { return node.node_id == restored->waiting_node_id; });
                if (found == frame->local.nodes.end() || found->language.target_asset_id.empty() ||
                    (callable->execution_model != blueprint::GraphExecutionModel::kHybridToken &&
                     (frame->next_node == 0 ||
                      frame->local.topological_order[frame->next_node - 1] != found->node_id)))
                    return Result<std::unique_ptr<Frame>>::Error(language_error(
                        ErrorCode::kCacheCorrupt,
                        "checkpoint parent continuation does not name its waiting call"));
                frame->waiting_call = &*found;
            }
        }
        std::map<std::string, std::vector<DataInputBinding>> bindings;
        for (const auto& edge : frame->local.edges) {
            if (edge.kind != blueprint::EdgeKind::kData) continue;
            bindings[edge.to_node_id].push_back(
                {edge.to_pin_id, edge.from_node_id, edge.from_pin_id,
                 edge.connection.resolution != compiler::PlanConnectionResolution::kUnknown &&
                         !edge.connection.upstream_schema_id.empty()
                     ? edge.connection.upstream_schema_id
                     : edge.schema_id,
                 edge.from_type_id, edge.to_type_id});
        }
        frame->binding_context = &context;
        for (const auto& node : frame->local.nodes) {
            frame->bound_node_ids.push_back(node.node_id);
            context.set_data_input_bindings(node.node_id, std::move(bindings[node.node_id]));
        }
        frame->debug_frame = std::move(frame_guard);
        active_asset_ids_.push_back(callable->asset_id);
        active_instance_paths_.push_back(frame->path);
        active_instance_keys_.push_back(frame->state_path);
        active_frame_ids_.push_back(frame->frame_id);
        transaction_frame_sources_[frame->frame_id] = {callable->asset_id, frame->path};
        frame->active_assets = &active_asset_ids_;
        frame->instance_paths = &active_instance_paths_;
        frame->frame_ids = &active_frame_ids_;
        frame->instance_keys = &active_instance_keys_;
        return Result<std::unique_ptr<Frame>>::Ok(std::move(frame));
    };
    std::vector<std::unique_ptr<Frame>> frames;
    if (resume_checkpoint_) {
        const auto checkpoint = std::move(*resume_checkpoint_);
        resume_checkpoint_.reset();
        for (const auto& saved : checkpoint.frames) {
            if (!frames.empty() &&
                (frames.back()->waiting_call == nullptr ||
                 frames.back()->waiting_call->language.target_asset_id != saved.asset_id ||
                 saved.call_site_path != frames.back()->path + "/" +
                                             frames.back()->waiting_call->node_id.substr(
                                                 frames.back()->frame_id.size() + 2)))
                return Result<LanguageInvocationResult>::Error(
                    language_error(ErrorCode::kCacheCorrupt,
                                   "checkpoint child does not match its parent call target"));
            auto restored = make_frame(saved.asset_id, saved.call_site_path, saved.inputs, &saved);
            if (!restored.ok()) return Result<LanguageInvocationResult>::Error(restored.status());
            frames.push_back(std::move(restored).value());
        }
        if (frames.back()->waiting_call != nullptr)
            return Result<LanguageInvocationResult>::Error(language_error(
                ErrorCode::kCacheCorrupt, "checkpoint leaf is waiting for a missing child"));
        for (std::size_t index = 0; index < frames.size(); ++index) {
            const auto& frame = *frames[index];
            if (index != 0 && frame.owned_node_begin < frames[index - 1]->owned_node_begin)
                return Result<LanguageInvocationResult>::Error(language_error(
                    ErrorCode::kCacheCorrupt, "checkpoint child ledger starts before its parent"));
            if ((index == 0 && frame.owned_node_begin != 0) ||
                frame.local.nodes.size() >
                    checkpoint.owned_node_ids.size() - frame.owned_node_begin)
                return Result<LanguageInvocationResult>::Error(language_error(
                    ErrorCode::kCacheCorrupt, "checkpoint frame rollback range is invalid"));
            for (std::size_t node_index = 0; node_index < frame.local.nodes.size(); ++node_index) {
                if (checkpoint.owned_node_ids[frame.owned_node_begin + node_index] !=
                    frame.local.nodes[node_index].node_id)
                    return Result<LanguageInvocationResult>::Error(language_error(
                        ErrorCode::kCacheCorrupt,
                        "checkpoint rollback ledger does not match its frame node range"));
            }
        }
        transaction_nodes_ = checkpoint.owned_node_ids;
        transaction_frame_sources_ = checkpoint.owned_frame_sources;
        const auto data_status =
            context.restore_node_checkpoint_data(checkpoint.owned_node_ids, checkpoint.scoped_data);
        if (!data_status.ok()) return Result<LanguageInvocationResult>::Error(data_status);
        const auto state_status = state_store_.commit(checkpoint.committed_state);
        if (!state_status.ok()) return Result<LanguageInvocationResult>::Error(state_status);
        invocation_counters_ = checkpoint.invocation_counters;
    } else {
        auto initial =
            make_frame(initial_callable_id, std::move(initial_path), std::move(initial_inputs));
        if (!initial.ok()) return Result<LanguageInvocationResult>::Error(initial.status());
        frames.push_back(std::move(initial).value());
    }
    const auto save_continuation = [&]() -> Result<LanguageInvocationResult> {
        LanguageExecutionCheckpoint checkpoint;
        checkpoint.source_run_id = context.run_id();
        checkpoint.program_digest = program_.digest;
        checkpoint.program_identity = language_program_identity(program_);
        checkpoint.scoped_data = context.checkpoint_node_data(transaction_nodes_);
        checkpoint.pending_state = pending_state;
        checkpoint.owned_node_ids = transaction_nodes_;
        const std::set<std::string> owned_nodes(transaction_nodes_.begin(),
                                                transaction_nodes_.end());
        for (const auto& [id, source] : transaction_frame_sources_) {
            const auto* callable = find_callable(program_, source.first);
            if (callable != nullptr &&
                std::all_of(callable->nodes.begin(), callable->nodes.end(), [&](const auto& node) {
                    return owned_nodes.contains(id + "::" + node.node_id);
                }))
                checkpoint.owned_frame_sources.emplace(id, source);
        }
        for (const auto& [key, value] : state_store_.snapshot())
            if (address_belongs_to_instance(key, context.run_id(), frames.front()->state_path))
                checkpoint.committed_state.emplace(key, value);
        for (const auto& [key, value] : invocation_counters_)
            if (address_belongs_to_instance(key, context.run_id(), frames.front()->path))
                checkpoint.invocation_counters.emplace(key, value);
        for (const auto& active : frames) {
            auto hybrid_json = active->hybrid_checkpoint_json;
            if (active->hybrid_wait_started && !hybrid_json.empty()) {
                auto hybrid = parse_hybrid_checkpoint(hybrid_json);
                if (!hybrid.ok()) return Result<LanguageInvocationResult>::Error(hybrid.status());
                const auto elapsed =
                    std::chrono::duration_cast<std::chrono::milliseconds>(
                        std::chrono::steady_clock::now() - *active->hybrid_wait_started)
                        .count();
                for (auto& loop : hybrid.value().loops)
                    loop.elapsed_ms += static_cast<std::uint64_t>(elapsed);
                auto encoded = serialize_hybrid_checkpoint(hybrid.value());
                if (!encoded.ok()) return Result<LanguageInvocationResult>::Error(encoded.status());
                hybrid_json = std::move(encoded).value();
            }
            checkpoint.frames.push_back(
                {active->callable->asset_id, active->callable->asset_digest, active->frame_id,
                 active->path, active->state_path, active->next_node, active->finished,
                 active->output.completed_with_recovery,
                 active->waiting_call == nullptr ? std::string{} : active->waiting_call->node_id,
                 active->inputs, active->output.outputs, std::move(hybrid_json),
                 active->owned_node_begin, active->previous_state,
                 std::vector<std::string>(active->absent_state.begin(),
                                          active->absent_state.end())});
        }
        auto serialized = serialize_language_checkpoint(checkpoint);
        if (!serialized.ok()) return Result<LanguageInvocationResult>::Error(serialized.status());
        LanguageInvocationResult paused;
        paused.frame_id = frames.front()->frame_id;
        paused.paused = true;
        paused.checkpoint_json = std::move(serialized).value();
        context.mark_paused("language:" + frames.front()->frame_id);
        return Result<LanguageInvocationResult>::Ok(std::move(paused));
    };
    struct FrameFailure {
        Status status;
    };
    const auto fail_frame = [&](Status status) -> Result<LanguageInvocationResult> {
        if (!failure_recorded_) {
            source_location_ = current_location_;
            failure_recorded_ = true;
        }
        throw FrameFailure{std::move(status)};
    };
    while (!frames.empty()) {
        try {
            auto& frame = *frames.back();
            const auto* callable = frame.callable;
            const auto& call_site_path = frame.path;
            const auto& frame_id = frame.frame_id;
            auto& local = frame.local;
            auto& output = frame.output;
            auto& inputs = frame.inputs;
            auto debug_controller = context.debug_controller();
            current_location_ = {callable->asset_id, call_site_path, {}, {}};
            diagnostic_call_path_ = "calls/" + call_site_path;
            diagnostic_node_.clear();
            if (context.cancellation_token().is_cancelled())
                return fail_frame(
                    Status::Error(ErrorCode::kCancelled, "callable execution cancelled",
                                  "runtime.language", {}, {}, "calls/" + call_site_path,
                                  "Resume from a validated checkpoint or run again."));
            if (context.pause_requested() && !frame.hybrid_completion) return save_continuation();
            if (frame.finished ||
                (callable->execution_model != blueprint::GraphExecutionModel::kHybridToken &&
                 frame.next_node == local.topological_order.size())) {
                if (callable->public_bindings.empty()) {
                    for (const auto& parameter : callable->signature.parameters) {
                        if (parameter.direction != blueprint::FunctionParameterDirection::kOutput ||
                            output.outputs.contains(parameter.id))
                            continue;
                        if (parameter.default_value.has_value())
                            output.outputs[parameter.id] =
                                encode_state_default(*parameter.default_value);
                        else if (parameter.required)
                            return fail_frame(language_error(
                                ErrorCode::kFieldMissing,
                                "required callable output was not produced: " + parameter.id));
                    }
                }
                auto completed = std::move(output);
                frames.pop_back();
                if (frames.empty())
                    return Result<LanguageInvocationResult>::Ok(std::move(completed));
                auto& parent = *frames.back();
                parent.output.completed_with_recovery =
                    parent.output.completed_with_recovery || completed.completed_with_recovery;
                const auto* call = parent.waiting_call;
                if (call == nullptr)
                    return fail_frame(language_error(ErrorCode::kRuntimeError,
                                                     "child frame has no continuation"));
                if (parent.callable->execution_model ==
                    blueprint::GraphExecutionModel::kHybridToken) {
                    parent.hybrid_completion =
                        HybridCallCompletion{Status::Ok(), std::move(completed.outputs),
                                             completed.frame_id, completed.completed_with_recovery};
                    parent.waiting_call = nullptr;
                    parent.pending_debug_node.reset();
                    continue;
                }
                for (const auto& pin : call->outputs) {
                    const auto value = completed.outputs.find(pin.pin_id);
                    if (value != completed.outputs.end())
                        context.put_data(call->node_id, pin.pin_id, pin.schema_id, pin.type_id,
                                         value->second);
                }
                emit_language_task(context, parent.local, *call,
                                   ExecutionEvent::Type::kTaskCompleted);
                parent.waiting_call = nullptr;
                parent.pending_debug_node.reset();
                continue;
            }
            if (callable->execution_model == blueprint::GraphExecutionModel::kHybridToken) {
                std::map<std::pair<std::string, std::string>, const compiler::PlanPinContract*>
                    public_inputs;
                for (const auto& binding : callable->public_bindings) {
                    if (binding.direction != blueprint::PinDirection::kInput ||
                        binding.kind != blueprint::PinKind::kData) {
                        continue;
                    }
                    const auto node_id = frame_id + "::" + binding.internal_node_id;
                    const auto* pin = find_callable_pin(local, node_id, binding.internal_pin_id);
                    if (pin == nullptr) {
                        return fail_frame(
                            language_error(ErrorCode::kFieldMissing,
                                           "composite public input targets a missing data pin"));
                    }
                    public_inputs.emplace(
                        std::make_pair(binding.internal_node_id, binding.internal_pin_id), pin);
                }
                for (const auto& [target, pin] : public_inputs) {
                    auto value =
                        materialize_bound_input(*callable, target.first, target.second, inputs);
                    if (value.is_error()) {
                        return fail_frame(value.status());
                    }
                    context.put_data(frame_id + "::" + target.first, target.second, pin->schema_id,
                                     pin->type_id, std::move(value).value());
                }

                HybridTokenExecutor executor(&executors_, adapters_, this);
                std::optional<HybridExecutionCheckpoint> checkpoint;
                if (!frame.hybrid_checkpoint_json.empty()) {
                    auto parsed = parse_hybrid_checkpoint(frame.hybrid_checkpoint_json);
                    if (!parsed.ok()) return fail_frame(parsed.status());
                    checkpoint = std::move(parsed).value();
                    if (frame.hybrid_wait_started) {
                        const auto elapsed =
                            std::chrono::duration_cast<std::chrono::milliseconds>(
                                std::chrono::steady_clock::now() - *frame.hybrid_wait_started)
                                .count();
                        for (auto& loop : checkpoint->loops)
                            loop.elapsed_ms += static_cast<std::uint64_t>(elapsed);
                        frame.hybrid_wait_started.reset();
                    }
                }
                auto step = executor.step(
                    local, context, checkpoint ? &*checkpoint : nullptr,
                    frame.hybrid_completion ? &*frame.hybrid_completion : nullptr, true);
                frame.hybrid_completion.reset();
                if (step.checkpoint) {
                    auto serialized = serialize_hybrid_checkpoint(*step.checkpoint);
                    if (!serialized.ok()) return fail_frame(serialized.status());
                    frame.hybrid_checkpoint_json = std::move(serialized).value();
                }
                if (step.call) {
                    frame.hybrid_wait_started = std::chrono::steady_clock::now();
                    const auto found = std::find_if(
                        local.nodes.begin(), local.nodes.end(),
                        [&](const auto& node) { return node.node_id == step.call->node_id; });
                    if (found == local.nodes.end())
                        return fail_frame(
                            language_error(ErrorCode::kCacheCorrupt,
                                           "hybrid continuation references an unknown call node"));
                    const auto child_node_begin = transaction_nodes_.size();
                    auto child = make_frame(
                        step.call->target_asset_id,
                        call_site_path + "/" + found->node_id.substr(frame_id.size() + 2),
                        std::move(step.call->inputs));
                    if (!child.ok()) {
                        if (!failure_recorded_) {
                            source_location_ = current_location_;
                            failure_recorded_ = true;
                        }
                        context.erase_node_data(std::vector<std::string>(
                            transaction_nodes_.begin() +
                                static_cast<std::ptrdiff_t>(child_node_begin),
                            transaction_nodes_.end()));
                        transaction_nodes_.resize(child_node_begin);
                        frame.hybrid_completion = HybridCallCompletion{child.status(), {}, {}};
                        continue;
                    }
                    frame.waiting_call = &*found;
                    frames.push_back(std::move(child).value());
                    continue;
                }
                const auto& execution = step.execution;
                output.completed_with_recovery =
                    output.completed_with_recovery || execution.completed_with_recovery;
                if (execution.paused != 0U) return save_continuation();
                if (execution.failed != 0U || execution.cancelled != 0U) {
                    const auto diagnostics = context.diagnostic_sink().collect_all();
                    return fail_frame(language_error(
                        execution.cancelled != 0U ? ErrorCode::kCancelled : ErrorCode::kTaskFailed,
                        diagnostics.empty() ? "composite hybrid call frame did not complete"
                                            : diagnostics.back().message));
                }
                for (const auto& binding : callable->public_bindings) {
                    if (binding.direction != blueprint::PinDirection::kOutput ||
                        binding.kind != blueprint::PinKind::kData) {
                        continue;
                    }
                    auto value = find_scoped_payload(context, local,
                                                     frame_id + "::" + binding.internal_node_id,
                                                     binding.internal_pin_id);
                    if (value.is_error()) {
                        return fail_frame(value.status());
                    }
                    auto extracted = extract_bound_field(value.value(), binding.field_path);
                    if (extracted.is_error()) {
                        return fail_frame(extracted.status());
                    }
                    output.outputs[binding.public_pin_id] = std::move(extracted).value();
                }
                frame.finished = true;
                continue;
            }

            const auto& node_id = local.topological_order[frame.next_node++];
            const auto found =
                std::find_if(local.nodes.begin(), local.nodes.end(),
                             [&](const auto& node) { return node.node_id == node_id; });
            if (found == local.nodes.end())
                return fail_frame(language_error(ErrorCode::kCacheCorrupt,
                                                 "callable topological order is invalid"));
            const auto& node = *found;
            const auto original_node_id = node.node_id.substr(frame_id.size() + 2);
            diagnostic_node_ = original_node_id;
            current_location_.node_id = original_node_id;
            if (debug_controller) debug_controller->update_current_node(frame_id, original_node_id);
            debug::DebugBoundary node_boundary;
            node_boundary.kind = debug::DebugBoundaryKind::kBeforeNode;
            node_boundary.asset_id = callable->asset_id;
            node_boundary.call_site_path = call_site_path;
            node_boundary.node_id = original_node_id;
            auto debug_node = node;
            debug_node.node_id = original_node_id;
            if (debug_controller) {
                const auto captured = debug::capture_node_watches(
                    debug_node, debug::DebugBoundaryKind::kBeforeNode, context, *debug_controller);
                if (!captured.ok()) return fail_frame(captured);
                const auto state_captured =
                    capture_state_watches(*callable, node, context.run_id(), frame.state_path,
                                          pending_state, state_store_, *debug_controller);
                if (!state_captured.ok()) return fail_frame(state_captured);
                const auto status = debug_controller->on_boundary(node_boundary);
                if (!status.ok()) return fail_frame(status);
            }
            auto node_guard = std::make_unique<DebugNodeGuard>(
                debug_controller, std::move(node_boundary), std::move(debug_node), context);
            LanguageTaskEvents task_events(context, local, node);
            try {
                if (node.language.kind == blueprint::LanguageNodeKind::kEntry ||
                    node.language.kind == blueprint::LanguageNodeKind::kEventEntry) {
                    for (const auto& pin : node.outputs) {
                        auto value = materialize_bound_input(*callable, original_node_id,
                                                             pin.pin_id, inputs);
                        if (value.ok()) {
                            context.put_data(node.node_id, pin.pin_id, pin.schema_id, pin.type_id,
                                             std::move(value).value());
                        } else if (!callable->public_bindings.empty()) {
                            return fail_frame(value.status());
                        } else {
                            const auto parameter = std::find_if(
                                callable->signature.parameters.begin(),
                                callable->signature.parameters.end(), [&](const auto& item) {
                                    return item.direction ==
                                               blueprint::FunctionParameterDirection::kInput &&
                                           item.id == pin.pin_id;
                                });
                            if (parameter != callable->signature.parameters.end() &&
                                parameter->default_value.has_value()) {
                                context.put_data(node.node_id, pin.pin_id, pin.schema_id,
                                                 pin.type_id,
                                                 encode_state_default(*parameter->default_value));
                            } else if (parameter != callable->signature.parameters.end() &&
                                       parameter->required) {
                                return fail_frame(value.status());
                            }
                        }
                    }
                    continue;
                }
                auto materialized = materialize_plan_node_inputs(local, node, context, adapters_);
                if (!materialized.ok()) return fail_frame(materialized);
                if (node.language.kind == blueprint::LanguageNodeKind::kReturn) {
                    for (const auto& pin : node.inputs)
                        if (context.has_data(node.node_id, pin.pin_id, pin.schema_id,
                                             pin.type_id)) {
                            const auto payload = context.get_data(node.node_id, pin.pin_id,
                                                                  pin.schema_id, pin.type_id);
                            bool mapped = false;
                            for (const auto& binding : callable->public_bindings) {
                                if (binding.direction != blueprint::PinDirection::kOutput ||
                                    binding.kind != blueprint::PinKind::kData ||
                                    binding.internal_node_id != original_node_id ||
                                    binding.internal_pin_id != pin.pin_id) {
                                    continue;
                                }
                                auto extracted = extract_bound_field(payload, binding.field_path);
                                if (extracted.is_error()) {
                                    return fail_frame(extracted.status());
                                }
                                output.outputs[binding.public_pin_id] =
                                    std::move(extracted).value();
                                mapped = true;
                            }
                            if (!mapped && callable->public_bindings.empty()) {
                                output.outputs[pin.pin_id] = payload;
                            }
                        }
                    continue;
                }
                if (node.language.kind == blueprint::LanguageNodeKind::kStateRead) {
                    const auto* cell = find_state_cell(*callable, node.language.state_id);
                    if (cell == nullptr)
                        return fail_frame(language_error(
                            ErrorCode::kFieldMissing, "state read references an undeclared cell"));
                    const auto address =
                        state_address(context.run_id(), frame.state_path, node.language.state_id);
                    auto value =
                        pending_state.contains(address)
                            ? std::optional<RunContext::DataPayload>(pending_state.at(address))
                            : state_store_.read(address);
                    if (!value) value = encode_state_default(cell->default_value);
                    if (value && !node.outputs.empty())
                        context.put_data(node.node_id, node.outputs.front().pin_id,
                                         node.outputs.front().schema_id,
                                         node.outputs.front().type_id, *value);
                    continue;
                }
                if (node.language.kind == blueprint::LanguageNodeKind::kStateWrite) {
                    const auto* cell = find_state_cell(*callable, node.language.state_id);
                    if (cell == nullptr)
                        return fail_frame(language_error(
                            ErrorCode::kFieldMissing, "state write references an undeclared cell"));
                    if (node.inputs.empty())
                        return fail_frame(
                            language_error(ErrorCode::kFieldMissing, "state write has no input"));
                    const auto& pin = node.inputs.front();
                    auto value =
                        context.get_data(node.node_id, pin.pin_id, pin.schema_id, pin.type_id);
                    if (value.size() > cell->max_bytes) {
                        return fail_frame(
                            language_error(ErrorCode::kResourceExhausted,
                                           "state write exceeds the declared cell byte budget"));
                    }
                    const auto address =
                        state_address(context.run_id(), frame.state_path, node.language.state_id);
                    for (auto& active : frames) {
                        if (active->previous_state.contains(address) ||
                            active->absent_state.contains(address))
                            continue;
                        const auto previous = pending_state.find(address);
                        if (previous != pending_state.end())
                            active->previous_state.emplace(address, previous->second);
                        else
                            active->absent_state.insert(address);
                    }
                    pending_state[address] = std::move(value);
                    continue;
                }
                if (node.language.kind == blueprint::LanguageNodeKind::kCall ||
                    node.language.kind == blueprint::LanguageNodeKind::kInterfaceCall) {
                    std::map<std::string, RunContext::DataPayload> child_inputs;
                    for (const auto& pin : node.inputs)
                        if (context.has_data(node.node_id, pin.pin_id, pin.schema_id,
                                             pin.type_id)) {
                            child_inputs[pin.pin_id] = context.get_data(node.node_id, pin.pin_id,
                                                                        pin.schema_id, pin.type_id);
                        }
                    auto child_path = call_site_path;
                    child_path += '/';
                    child_path += original_node_id;
                    auto child = make_frame(node.language.target_asset_id, std::move(child_path),
                                            std::move(child_inputs));
                    if (!child.ok()) return fail_frame(child.status());
                    frame.waiting_call = &node;
                    task_events.deferred = true;
                    frame.pending_debug_node = std::move(node_guard);
                    frames.push_back(std::move(child).value());
                    continue;
                }
                const auto* executor = executors_.find_executor(node);
                if (executor == nullptr)
                    return fail_frame(language_error(ErrorCode::kCapabilityMissing,
                                                     "callable node executor is missing"));
                (*executor)(node, context);
                auto domain_output = detail::validate_domain_node_values(node, context, true);
                if (!domain_output.ok()) return fail_frame(domain_output);
            } catch (const std::exception& exception) {
                return fail_frame(language_error(context.cancellation_token().is_cancelled()
                                                     ? ErrorCode::kCancelled
                                                     : ErrorCode::kTaskFailed,
                                                 exception.what()));
            }
        } catch (const FrameFailure& failure) {
            source_location_.pin_id = failure.status.pin_id();
            std::size_t handler = frames.size();
            if (failure.status.code() != ErrorCode::kCancelled) {
                for (std::size_t index = frames.size(); index-- > 0;) {
                    if (frames[index]->callable->execution_model ==
                            blueprint::GraphExecutionModel::kHybridToken &&
                        frames[index]->waiting_call != nullptr) {
                        handler = index;
                        break;
                    }
                }
            }
            for (std::size_t index = handler == frames.size() ? 0 : handler + 1;
                 index < frames.size(); ++index) {
                auto& active = frames[index];
                if (active->waiting_call && active->callable->execution_model !=
                                                blueprint::GraphExecutionModel::kHybridToken) {
                    emit_language_task(context, active->local, *active->waiting_call,
                                       failure.status.code() == ErrorCode::kCancelled
                                           ? ExecutionEvent::Type::kTaskCancelled
                                           : ExecutionEvent::Type::kTaskFailed);
                    active->waiting_call = nullptr;
                }
            }
            if (handler == frames.size())
                return Result<LanguageInvocationResult>::Error(failure.status);
            if (handler + 1 >= frames.size())
                return Result<LanguageInvocationResult>::Error(failure.status);
            auto& failed_root = *frames[handler + 1];
            for (const auto& [key, value] : failed_root.previous_state) pending_state[key] = value;
            for (const auto& key : failed_root.absent_state) pending_state.erase(key);
            const auto begin = failed_root.owned_node_begin;
            context.erase_node_data(std::vector<std::string>(
                transaction_nodes_.begin() + static_cast<std::ptrdiff_t>(begin),
                transaction_nodes_.end()));
            transaction_nodes_.resize(begin);
            while (frames.size() > handler + 1) frames.pop_back();
            auto& parent = *frames.back();
            parent.hybrid_completion = HybridCallCompletion{
                Status::Error(failure.status.code(), failure.status.message(),
                              failure.status.location(), source_location_.node_id,
                              source_location_.pin_id, "calls/" + source_location_.call_site_path,
                              failure.status.suggestion()),
                {},
                {}};
            parent.waiting_call = nullptr;
            parent.pending_debug_node.reset();
        }
    }
    return Result<LanguageInvocationResult>::Error(
        language_error(ErrorCode::kRuntimeError, "call frame stack ended without a result"));
}

}  // namespace openocean::runtime
