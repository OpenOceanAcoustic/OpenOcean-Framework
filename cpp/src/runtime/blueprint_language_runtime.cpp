#include "openocean/runtime/blueprint_language_runtime.hpp"

#include "openocean/hashing/hash_builder.hpp"
#include "openocean/cache/fingerprint.hpp"
#include "openocean/cache/cache_store.hpp"
#include "openocean/debug/watch_capture.hpp"
#include "openocean/runtime/hybrid_token_executor.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <set>

namespace openocean::runtime {
namespace {

std::string state_address(std::string_view run_id, std::string_view call_path, std::string_view state_id) {
    return std::to_string(run_id.size()) + ":" + std::string(run_id) + "/" +
           std::to_string(call_path.size()) + ":" + std::string(call_path) + "/" + std::string(state_id);
}

std::string instance_key(const std::string& path, const std::vector<std::string>& paths,
                         const std::vector<std::string>& keys) {
    if (!paths.empty() && path.starts_with(paths.back() + "/")) {
        const auto component = path.substr(paths.back().size() + 1);
        return keys.back() + "/" + std::to_string(component.size()) + ":" + component;
    }
    return std::to_string(path.size()) + ":" + path;
}

Status language_error(ErrorCode code, std::string message) {
    return Status::Error(code, std::move(message), "runtime.language");
}

const compiler::CompiledCallable* find_callable(
    const compiler::LanguageProgram& program, std::string_view asset_id) {
    const auto found = std::find_if(program.callables.begin(), program.callables.end(),
                                    [&](const auto& value) { return value.asset_id == asset_id; });
    return found == program.callables.end() ? nullptr : &*found;
}

const blueprint::StateCellSpec* find_state_cell(
    const compiler::CompiledCallable& callable, std::string_view state_id) {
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
        const auto length = end == std::string_view::npos ? path.size() - start
                                                          : end - start;
        if (length == 0U || segments.size() >= 64U) {
            return Result<std::vector<std::string>>::Error(language_error(
                ErrorCode::kInvalidArgument,
                "composite public binding field path is empty or too deep"));
        }
        auto segment = std::string(path.substr(start, length));
        if (segment.find('\0') != std::string::npos) {
            return Result<std::vector<std::string>>::Error(language_error(
                ErrorCode::kInvalidArgument,
                "composite public binding field path contains NUL"));
        }
        segments.push_back(std::move(segment));
        if (end == std::string_view::npos) break;
        start = end + 1U;
    }
    return Result<std::vector<std::string>>::Ok(std::move(segments));
}

Result<RunContext::DataPayload> extract_bound_field(
    const RunContext::DataPayload& payload, std::string_view field_path) {
    if (field_path.empty()) return Result<RunContext::DataPayload>::Ok(payload);
    auto segments = split_field_path(field_path);
    if (segments.is_error()) {
        return Result<RunContext::DataPayload>::Error(segments.status());
    }
    try {
        const nlohmann::json root = nlohmann::json::parse(
            std::string(payload.begin(), payload.end()));
        const nlohmann::json* current = &root;
        for (const auto& segment : segments.value()) {
            if (!current->is_object() || !current->contains(segment)) {
                return Result<RunContext::DataPayload>::Error(language_error(
                    ErrorCode::kFieldMissing,
                    "composite output binding field is missing"));
            }
            current = &current->at(segment);
        }
        const auto encoded = current->dump();
        return Result<RunContext::DataPayload>::Ok(
            RunContext::DataPayload(encoded.begin(), encoded.end()));
    } catch (const nlohmann::json::exception&) {
        return Result<RunContext::DataPayload>::Error(language_error(
            ErrorCode::kJsonSyntax,
            "composite output binding requires valid JSON payload"));
    }
}

Result<RunContext::DataPayload> materialize_bound_input(
    const compiler::CompiledCallable& callable,
    std::string_view internal_node_id,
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
                  ErrorCode::kFieldMissing,
                  "callable input was not provided"))
            : Result<RunContext::DataPayload>::Ok(direct->second);
    }
    if (bindings.size() == 1U && bindings.front()->field_path.empty()) {
        const auto value = inputs.find(bindings.front()->public_pin_id);
        return value == inputs.end()
            ? Result<RunContext::DataPayload>::Error(language_error(
                  ErrorCode::kFieldMissing,
                  "composite public input was not provided"))
            : Result<RunContext::DataPayload>::Ok(value->second);
    }

    nlohmann::json materialized = nlohmann::json::object();
    for (const auto* binding : bindings) {
        const auto value = inputs.find(binding->public_pin_id);
        if (value == inputs.end()) {
            return Result<RunContext::DataPayload>::Error(language_error(
                ErrorCode::kFieldMissing,
                "composite public input field was not provided"));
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
            field_value = nlohmann::json::parse(
                std::string(value->second.begin(), value->second.end()));
        } catch (const nlohmann::json::exception&) {
            return Result<RunContext::DataPayload>::Error(language_error(
                ErrorCode::kJsonSyntax,
                "composite public input field must contain valid JSON"));
        }
        nlohmann::json* current = &materialized;
        for (std::size_t index = 0; index + 1U < segments.value().size(); ++index) {
            auto& next = (*current)[segments.value()[index]];
            if (next.is_null()) next = nlohmann::json::object();
            if (!next.is_object()) {
                return Result<RunContext::DataPayload>::Error(language_error(
                    ErrorCode::kTypeMismatch,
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

const compiler::PlanPinContract* find_callable_pin(
    const compiler::ExecutionPlan& plan, std::string_view node_id,
    std::string_view pin_id) {
    const auto node = std::find_if(plan.nodes.begin(), plan.nodes.end(),
                                   [&](const auto& value) {
                                       return value.node_id == node_id;
                                   });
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

Result<RunContext::DataPayload> find_scoped_payload(
    const RunContext& context, const compiler::ExecutionPlan& plan,
    std::string_view node_id, std::string_view pin_id) {
    const auto* pin = find_callable_pin(plan, node_id, pin_id);
    if (pin == nullptr) {
        return Result<RunContext::DataPayload>::Error(language_error(
            ErrorCode::kFieldMissing,
            "composite output binding targets a missing data pin"));
    }
    if (context.has_data(std::string(node_id), std::string(pin_id),
                         pin->schema_id, pin->type_id)) {
        return Result<RunContext::DataPayload>::Ok(context.get_data(
            std::string(node_id), std::string(pin_id), pin->schema_id, pin->type_id));
    }

    const std::string suffix = std::string(1, '\x1f') + std::string(node_id) +
                               '\x1f' + std::string(pin_id) + '\x1f' +
                               pin->schema_id + '\x1f' + pin->type_id;
    std::optional<RunContext::DataPayload> value;
    for (const auto& [key, payload] : context.checkpoint_data()) {
        if (key.size() < suffix.size() ||
            key.compare(key.size() - suffix.size(), suffix.size(), suffix) != 0) {
            continue;
        }
        if (value.has_value()) {
            return Result<RunContext::DataPayload>::Error(language_error(
                ErrorCode::kSchemaViolation,
                "composite output binding resolves to multiple execution contexts"));
        }
        value = payload;
    }
    if (!value.has_value()) {
        return Result<RunContext::DataPayload>::Error(language_error(
            ErrorCode::kFieldMissing,
            "composite output binding was not produced"));
    }
    return Result<RunContext::DataPayload>::Ok(std::move(*value));
}

class DebugFrameGuard {
public:
    DebugFrameGuard(std::shared_ptr<debug::DebugController> controller,
                    debug::DebugCallFrame frame)
        : controller_(std::move(controller)), frame_id_(frame.frame_id),
          asset_id_(frame.asset_id), call_site_path_(frame.call_site_path) {
        if (controller_) controller_->push_call_frame(std::move(frame));
    }
    ~DebugFrameGuard() {
        if (!controller_) return;
        debug::DebugBoundary boundary;
        boundary.kind = debug::DebugBoundaryKind::kCallableReturn;
        boundary.asset_id = asset_id_;
        boundary.call_site_path = call_site_path_;
        (void)controller_->on_boundary(std::move(boundary));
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
                   debug::DebugBoundary boundary, compiler::PlanNode node,
                   RunContext& context)
        : controller_(std::move(controller)), boundary_(std::move(boundary)),
          node_(std::move(node)), context_(context) {}
    ~DebugNodeGuard() {
        if (!controller_) return;
        boundary_.kind = debug::DebugBoundaryKind::kAfterNode;
        (void)debug::capture_node_watches(
            node_, debug::DebugBoundaryKind::kAfterNode, context_, *controller_);
        (void)controller_->on_boundary(std::move(boundary_));
    }
private:
    std::shared_ptr<debug::DebugController> controller_;
    debug::DebugBoundary boundary_;
    compiler::PlanNode node_;
    RunContext& context_;
};

Status capture_state_watches(
    const compiler::CompiledCallable& callable, const compiler::PlanNode& node,
    std::string_view run_id, std::string_view call_site_path,
    const std::map<std::string, RunContext::DataPayload>& pending,
    const LanguageStateStore& store, debug::DebugController& controller) {
    auto values = controller.watch_values();
    const auto config = controller.config();
    for (const auto& watch : config.watches) {
        if (watch.kind != debug::DebugWatchKind::kStateCell ||
            watch.state_id != node.language.state_id) continue;
        const auto* cell = find_state_cell(callable, watch.state_id);
        if (cell == nullptr) return language_error(
            ErrorCode::kFieldMissing, "state watch references an undeclared cell");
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
        value.preview.assign(bytes->begin(), bytes->begin() +
            static_cast<std::ptrdiff_t>(std::min(bytes->size(), config.max_watch_preview_bytes)));
        value.pending = pending_value != pending.end();
        values.push_back(std::move(value));
    }
    controller.set_watch_values(std::move(values));
    return Status::Ok();
}

Result<cache::CacheKey> pure_cache_key(
    const compiler::LanguageProgram& program,
    const compiler::CompiledCallable& callable,
    std::string_view call_site,
    const std::map<std::string, RunContext::DataPayload>& inputs) {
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
            nlohmann::json::parse(body).get<
                std::map<std::string, RunContext::DataPayload>>());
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

Status LanguageStateStore::commit(
    const std::map<std::string, RunContext::DataPayload>& writes,
    std::size_t run_budget) {
    std::lock_guard lock(mutex_);
    auto candidate = values_;
    for (const auto& [address, value] : writes) candidate[address] = value;
    std::size_t bytes = 0;
    for (const auto& [address, value] : candidate) {
        if (address.empty() || address.find('\0') != std::string::npos ||
            value.size() > 1024U * 1024U || bytes > run_budget - std::min(run_budget, value.size())) {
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

Status LanguageStateStore::restore(
    std::map<std::string, RunContext::DataPayload> values, std::size_t run_budget) {
    LanguageStateStore candidate;
    auto status = candidate.commit(values, run_budget);
    if (!status.ok()) return status;
    std::lock_guard lock(mutex_);
    values_ = std::move(values);
    return Status::Ok();
}

BlueprintLanguageRuntime::BlueprintLanguageRuntime(
    const compiler::LanguageProgram& program, const NodeExecutorRegistry& executors,
    const ContractAdapterExecutorRegistry* adapters, LanguageStateStore& state_store)
    : program_(program), executors_(executors), adapters_(adapters), state_store_(state_store) {}

Result<LanguageInvocationResult> BlueprintLanguageRuntime::invoke(
    std::string_view callable_asset_id, std::string call_site_path,
    std::map<std::string, RunContext::DataPayload> inputs, RunContext& context) {
    std::lock_guard<std::recursive_mutex> lock(invoke_mutex_);
    const bool outermost = invoke_depth_++ == 0;
    struct InvocationScope {
        std::size_t& depth;
        ~InvocationScope() { --depth; }
    } invocation_scope{invoke_depth_};
    if (outermost) { pending_state_.clear(); transaction_nodes_.clear(); }
    else if (!active_instance_paths_.empty()) {
        const auto prefix = active_frame_ids_.back() + "::";
        const auto separator = call_site_path.find(prefix);
        if (separator != std::string::npos)
            call_site_path = active_instance_paths_.back() + "/" + call_site_path.substr(separator + prefix.size());
    }
    if (context.cancellation_token().is_cancelled()) return Result<LanguageInvocationResult>::Error(
        language_error(ErrorCode::kCancelled, "callable invocation cancelled before execution"));
    if (std::find(active_asset_ids_.begin(), active_asset_ids_.end(), callable_asset_id) != active_asset_ids_.end())
        return Result<LanguageInvocationResult>::Error(language_error(ErrorCode::kCycleDetected,
            "recursive compiled callable invocation is forbidden"));
    const auto* callable = find_callable(program_, callable_asset_id);
    if (callable == nullptr) return Result<LanguageInvocationResult>::Error(
        language_error(ErrorCode::kMissingDependency, "compiled callable is missing"));
    std::optional<cache::CacheKey> key;
    if (callable->signature.kind == blueprint::CallableKind::kPureFunction &&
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
                                   std::to_string(invocation_counters_[state_address(context.run_id(), call_site_path, "invocation")]++);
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
            context.erase_node_data(std::vector<std::string>(nodes.begin() + static_cast<std::ptrdiff_t>(begin), nodes.end()));
            nodes.resize(begin);
        }
    } payload_rollback{context, transaction_nodes_, transaction_nodes_.size()};
    const auto state_before = pending_state_;
    auto result = invoke_frame(callable_asset_id, std::move(call_site_path),
                               std::move(inputs), context, pending_state_, active_asset_ids_.size());
    if (result.ok() && context.cancellation_token().is_cancelled()) result = Result<LanguageInvocationResult>::Error(
        language_error(ErrorCode::kCancelled, "callable invocation cancelled before commit"));
    if (!result.ok()) {
        pending_state_ = state_before;
        if (result.status().field_path().empty()) {
            const auto status = result.status();
            result = Result<LanguageInvocationResult>::Error(Status::Error(status.code(), status.message(),
                status.location(), diagnostic_node_, status.pin_id(), diagnostic_call_path_,
                "Inspect the nested callable and its declared input/output and state contracts."));
        }
        if (auto controller = context.debug_controller()) {
            debug::DebugBoundary boundary;
            boundary.kind = debug::DebugBoundaryKind::kStateRollback;
            (void)controller->on_boundary(std::move(boundary));
        }
        return result;
    }
    if (!outermost) { payload_rollback.committed = true; return result; }
    auto committed = state_store_.commit(pending_state_);
    if (!committed.ok()) { pending_state_ = state_before; return Result<LanguageInvocationResult>::Error(committed); }
    payload_rollback.committed = true;
    if (auto controller = context.debug_controller()) {
        debug::DebugBoundary boundary;
        boundary.kind = debug::DebugBoundaryKind::kStateCommit;
        (void)controller->on_boundary(std::move(boundary));
    }
    result.value().state_digest = state_store_.digest();
    if (key.has_value() && context.cache_store() != nullptr) {
        auto status = context.cache_store()->put(*key, pure_cache_entry(result.value()));
        if (!status.ok()) context.diagnostic_sink().emit(
            diagnostics::Diagnostic::from_status(status, context.run_id()));
    }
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
        ~Frame() {
            if (active_assets == nullptr) return;
            const auto found = std::find(active_assets->begin(), active_assets->end(), callable->asset_id);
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
                                std::map<std::string, RunContext::DataPayload> inputs)
                                -> Result<std::unique_ptr<Frame>> {
        diagnostic_call_path_ = "calls/" + call_site_path;
        diagnostic_node_.clear();
        if (active_asset_ids_.size() >= 64) return Result<std::unique_ptr<Frame>>::Error(
            language_error(ErrorCode::kResourceExhausted, "language call depth exceeds 64"));
        const auto* callable = find_callable(program_, callable_asset_id);
        if (callable == nullptr) return Result<std::unique_ptr<Frame>>::Error(
            language_error(ErrorCode::kMissingDependency, "compiled callable is missing"));
        if (callable->signature.kind == blueprint::CallableKind::kPureFunction &&
            (!callable->state_cells.empty() || std::any_of(callable->nodes.begin(), callable->nodes.end(), [](const auto& node) {
                return node.execution.stateful || !node.execution.deterministic ||
                    node.language.kind == blueprint::LanguageNodeKind::kStateWrite ||
                    node.language.kind == blueprint::LanguageNodeKind::kStateRead ||
                    node.language.kind == blueprint::LanguageNodeKind::kEventEmit;
            }))) return Result<std::unique_ptr<Frame>>::Error(language_error(ErrorCode::kSchemaViolation,
                "pure callable contains stateful or nondeterministic execution"));
        if (!active_asset_ids_.empty()) {
            const auto* parent = find_callable(program_, active_asset_ids_.back());
            if (parent != nullptr && parent->signature.kind == blueprint::CallableKind::kPureFunction &&
                callable->signature.kind != blueprint::CallableKind::kPureFunction)
                return Result<std::unique_ptr<Frame>>::Error(language_error(ErrorCode::kSchemaViolation,
                    "pure callable cannot invoke an effectful child"));
        }
        if (callable->max_call_depth == 0U || active_asset_ids_.size() >= callable->max_call_depth) {
            return Result<std::unique_ptr<Frame>>::Error(language_error(
                ErrorCode::kResourceExhausted,
                "composite call depth exceeds the package limit"));
        }
        if (std::find(active_asset_ids_.begin(), active_asset_ids_.end(), callable->asset_id) != active_asset_ids_.end()) {
            return Result<std::unique_ptr<Frame>>::Error(language_error(ErrorCode::kCycleDetected,
                "recursive compiled callable invocation is forbidden"));
        }
        if (callable->execution_model != blueprint::GraphExecutionModel::kHybridToken) {
            std::set<std::string> ordered(callable->topological_order.begin(), callable->topological_order.end());
            if (ordered.size() != callable->nodes.size() || ordered.size() != callable->topological_order.size() ||
                std::any_of(callable->nodes.begin(), callable->nodes.end(), [&](const auto& node) { return !ordered.contains(node.node_id); }))
                return Result<std::unique_ptr<Frame>>::Error(language_error(ErrorCode::kCacheCorrupt,
                    "callable topological order must contain every node exactly once"));
        }
        const auto invocation = invocation_counters_[state_address(context.run_id(), call_site_path, "invocation")]++;
        const auto frame_id = call_site_path + "#" + std::to_string(invocation);
        auto debug_controller = context.debug_controller();
        auto frame_guard = std::make_unique<DebugFrameGuard>(debug_controller, debug::DebugCallFrame{
            .frame_id=frame_id,.asset_id=callable->asset_id,.asset_digest=callable->asset_digest,
            .call_site_path=call_site_path,.current_node_id={}});
        if (debug_controller) {
            debug::DebugBoundary boundary;
            boundary.kind = debug::DebugBoundaryKind::kCallableEnter;
            boundary.asset_id = callable->asset_id;
            boundary.call_site_path = call_site_path;
            const auto status = debug_controller->on_boundary(std::move(boundary));
            if (!status.ok()) return Result<std::unique_ptr<Frame>>::Error(status);
        }

        compiler::ExecutionPlan local;
        local.id = "language." + callable->asset_id;
        local.graph_id = callable->asset_id;
        local.version = callable->execution_model == blueprint::GraphExecutionModel::kHybridToken
            ? (callable->control_flow.outcome_routes.empty() ? 4U : 5U) : 3U;
        local.context_schema_version =
            callable->execution_model == blueprint::GraphExecutionModel::kHybridToken ? 1U : 0U;
        local.execution_model = callable->execution_model;
        local.nodes = callable->nodes;
        local.edges = callable->edges;
        local.topological_order = callable->topological_order;
        local.control_flow = callable->control_flow;
        for (auto& node : local.nodes) {
            node.node_id = frame_id + "::" + node.node_id;
            transaction_nodes_.push_back(node.node_id);
        }
        for (auto& edge : local.edges) {
            edge.from_node_id = frame_id + "::" + edge.from_node_id;
            edge.to_node_id = frame_id + "::" + edge.to_node_id;
        }
        for (auto& id : local.topological_order) id = frame_id + "::" + id;
        if (!local.control_flow.entry_node_id.empty()) {
            local.control_flow.entry_node_id = frame_id + "::" +
                                               local.control_flow.entry_node_id;
        }
        for (auto& successor : local.control_flow.successors) {
            successor.source_node_id = frame_id + "::" + successor.source_node_id;
            successor.target_node_id = frame_id + "::" + successor.target_node_id;
        }
        for (auto& route : local.control_flow.outcome_routes) {
            route.source_node_id = frame_id + "::" + route.source_node_id;
            if (!route.target_node_id.empty()) route.target_node_id = frame_id + "::" + route.target_node_id;
        }
        for (auto& loop : local.control_flow.loops) {
            loop.node_id = frame_id + "::" + loop.node_id;
        }

        for (const auto& [node_id, payload] : callable->node_payloads) {
            const auto local_node_id = frame_id + "::" + node_id;
            const auto node = std::find_if(
                local.nodes.begin(), local.nodes.end(), [&](const auto& item) {
                    return item.node_id == local_node_id;
                });
            if (node == local.nodes.end()) {
                return Result<std::unique_ptr<Frame>>::Error(language_error(
                    ErrorCode::kCacheCorrupt,
                    "compiled callable payload references a missing node"));
            }
            std::string text;
            try {
                text = payload.dump();
            } catch (const nlohmann::json::exception&) {
                return Result<std::unique_ptr<Frame>>::Error(language_error(
                    ErrorCode::kJsonSyntax,
                    "compiled callable fixed payload cannot be serialized"));
            }
            const RunContext::DataPayload bytes(text.begin(), text.end());
            std::size_t seeded = 0;
            for (const auto& pin : node->inputs) {
                if (pin.kind != blueprint::PinKind::kData) continue;
                context.put_data(node->node_id, pin.pin_id, pin.schema_id, pin.type_id,
                                 bytes);
                ++seeded;
            }
            if (seeded != 0U) {
                context.merge_node_provenance_attributes(node->node_id, {
                    {"blueprint.fixed_input.seeded", "true"},
                    {"blueprint.fixed_input.pin_count", std::to_string(seeded)},
                });
            }
        }

        auto frame = std::make_unique<Frame>();
        frame->callable = callable;
        frame->state_path = instance_key(call_site_path, active_instance_paths_, active_instance_keys_);
        frame->path = std::move(call_site_path);
        frame->frame_id = frame_id;
        frame->inputs = std::move(inputs);
        frame->local = std::move(local);
        frame->output.frame_id = frame_id;
        frame->debug_frame = std::move(frame_guard);
        active_asset_ids_.push_back(callable->asset_id);
        active_instance_paths_.push_back(frame->path);
        active_instance_keys_.push_back(frame->state_path);
        active_frame_ids_.push_back(frame->frame_id);
        frame->active_assets = &active_asset_ids_;
        frame->instance_paths = &active_instance_paths_;
        frame->frame_ids = &active_frame_ids_;
        frame->instance_keys = &active_instance_keys_;
        return Result<std::unique_ptr<Frame>>::Ok(std::move(frame));
    };
    auto initial = make_frame(initial_callable_id, std::move(initial_path), std::move(initial_inputs));
    if (!initial.ok()) return Result<LanguageInvocationResult>::Error(initial.status());
    std::vector<std::unique_ptr<Frame>> frames;
    frames.push_back(std::move(initial).value());
    while (!frames.empty()) {
        auto& frame = *frames.back();
        const auto* callable = frame.callable;
        const auto& call_site_path = frame.path;
        const auto& frame_id = frame.frame_id;
        auto& local = frame.local;
        auto& output = frame.output;
        auto& inputs = frame.inputs;
        auto debug_controller = context.debug_controller();
        diagnostic_call_path_ = "calls/" + call_site_path;
        diagnostic_node_.clear();
        if (context.cancellation_token().is_cancelled()) return Result<LanguageInvocationResult>::Error(
            Status::Error(ErrorCode::kCancelled, "callable execution cancelled", "runtime.language",
                          {}, {}, "calls/" + call_site_path, "Resume from a validated checkpoint or run again."));
        if (frame.finished || (callable->execution_model != blueprint::GraphExecutionModel::kHybridToken &&
                               frame.next_node == local.topological_order.size())) {
            if (callable->public_bindings.empty()) {
                for (const auto& parameter : callable->signature.parameters) {
                    if (parameter.direction != blueprint::FunctionParameterDirection::kOutput ||
                        output.outputs.contains(parameter.id)) continue;
                    if (parameter.default_value.has_value()) output.outputs[parameter.id] = encode_state_default(*parameter.default_value);
                    else if (parameter.required) return Result<LanguageInvocationResult>::Error(
                        language_error(ErrorCode::kFieldMissing, "required callable output was not produced: " + parameter.id));
                }
            }
            auto completed = std::move(output);
            frames.pop_back();
            if (frames.empty()) return Result<LanguageInvocationResult>::Ok(std::move(completed));
            auto& parent = *frames.back();
            const auto* call = parent.waiting_call;
            if (call == nullptr) return Result<LanguageInvocationResult>::Error(
                language_error(ErrorCode::kRuntimeError, "child frame has no continuation"));
            for (const auto& pin : call->outputs) {
                const auto value = completed.outputs.find(pin.pin_id);
                if (value != completed.outputs.end()) context.put_data(
                    call->node_id, pin.pin_id, pin.schema_id, pin.type_id, value->second);
            }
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
                    return Result<LanguageInvocationResult>::Error(language_error(
                        ErrorCode::kFieldMissing,
                        "composite public input targets a missing data pin"));
                }
                public_inputs.emplace(
                    std::make_pair(binding.internal_node_id, binding.internal_pin_id), pin);
            }
            for (const auto& [target, pin] : public_inputs) {
                auto value = materialize_bound_input(
                    *callable, target.first, target.second, inputs);
                if (value.is_error()) {
                    return Result<LanguageInvocationResult>::Error(value.status());
                }
                context.put_data(frame_id + "::" + target.first, target.second,
                                 pin->schema_id, pin->type_id,
                                 std::move(value).value());
            }

            HybridTokenExecutor executor(&executors_, adapters_, this);
            const auto execution = executor.execute(local, context);
            if (execution.failed != 0U || execution.cancelled != 0U ||
                execution.paused != 0U) {
                return Result<LanguageInvocationResult>::Error(language_error(
                    execution.paused != 0U ? ErrorCode::kCapabilityMissing :
                        (execution.cancelled != 0U ? ErrorCode::kCancelled : ErrorCode::kTaskFailed),
                    execution.paused != 0U
                        ? "durable nested pause requires serialized call-stack checkpoint support"
                        : "composite hybrid call frame did not complete"));
            }
            for (const auto& binding : callable->public_bindings) {
                if (binding.direction != blueprint::PinDirection::kOutput ||
                    binding.kind != blueprint::PinKind::kData) {
                    continue;
                }
                auto value = find_scoped_payload(
                    context, local, frame_id + "::" + binding.internal_node_id,
                    binding.internal_pin_id);
                if (value.is_error()) {
                    return Result<LanguageInvocationResult>::Error(value.status());
                }
                auto extracted = extract_bound_field(value.value(), binding.field_path);
                if (extracted.is_error()) {
                    return Result<LanguageInvocationResult>::Error(extracted.status());
                }
                output.outputs[binding.public_pin_id] = std::move(extracted).value();
            }
            frame.finished = true;
            continue;
        }

        const auto& node_id = local.topological_order[frame.next_node++];
        const auto found = std::find_if(local.nodes.begin(), local.nodes.end(),
                                        [&](const auto& node) { return node.node_id == node_id; });
        if (found == local.nodes.end()) return Result<LanguageInvocationResult>::Error(
            language_error(ErrorCode::kCacheCorrupt, "callable topological order is invalid"));
        const auto& node = *found;
        const auto original_node_id = node.node_id.substr(frame_id.size() + 2);
        diagnostic_node_ = original_node_id;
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
            if (!captured.ok()) return Result<LanguageInvocationResult>::Error(captured);
            const auto state_captured = capture_state_watches(
                *callable, node, context.run_id(), frame.state_path, pending_state, state_store_, *debug_controller);
            if (!state_captured.ok()) return Result<LanguageInvocationResult>::Error(state_captured);
            const auto status = debug_controller->on_boundary(node_boundary);
            if (!status.ok()) return Result<LanguageInvocationResult>::Error(status);
        }
        auto node_guard = std::make_unique<DebugNodeGuard>(debug_controller, std::move(node_boundary),
                                  std::move(debug_node), context);
        try {
            if (node.language.kind == blueprint::LanguageNodeKind::kEntry ||
                node.language.kind == blueprint::LanguageNodeKind::kEventEntry) {
                for (const auto& pin : node.outputs) {
                    auto value = materialize_bound_input(
                        *callable, original_node_id, pin.pin_id, inputs);
                    if (value.ok()) {
                        context.put_data(node.node_id, pin.pin_id,
                                         pin.schema_id, pin.type_id,
                                         std::move(value).value());
                    } else if (!callable->public_bindings.empty()) {
                        return Result<LanguageInvocationResult>::Error(value.status());
                    } else {
                        const auto parameter = std::find_if(callable->signature.parameters.begin(), callable->signature.parameters.end(),
                            [&](const auto& item) { return item.direction == blueprint::FunctionParameterDirection::kInput && item.id == pin.pin_id; });
                        if (parameter != callable->signature.parameters.end() && parameter->default_value.has_value()) {
                            context.put_data(node.node_id, pin.pin_id, pin.schema_id, pin.type_id, encode_state_default(*parameter->default_value));
                        } else if (parameter != callable->signature.parameters.end() && parameter->required) {
                            return Result<LanguageInvocationResult>::Error(value.status());
                        }
                    }
                }
                continue;
            }
            auto materialized = materialize_plan_node_inputs(local, node, context, adapters_);
            if (!materialized.ok()) return Result<LanguageInvocationResult>::Error(materialized);
            if (node.language.kind == blueprint::LanguageNodeKind::kReturn) {
                for (const auto& pin : node.inputs) if (context.has_data(
                    node.node_id, pin.pin_id, pin.schema_id, pin.type_id)) {
                    const auto payload = context.get_data(
                        node.node_id, pin.pin_id, pin.schema_id, pin.type_id);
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
                            return Result<LanguageInvocationResult>::Error(
                                extracted.status());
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
                if (cell == nullptr) return Result<LanguageInvocationResult>::Error(
                    language_error(ErrorCode::kFieldMissing,
                                   "state read references an undeclared cell"));
                const auto address = state_address(context.run_id(), frame.state_path, node.language.state_id);
                auto value = pending_state.contains(address)
                    ? std::optional<RunContext::DataPayload>(pending_state.at(address))
                    : state_store_.read(address);
                if (!value) value = encode_state_default(cell->default_value);
                if (value && !node.outputs.empty()) context.put_data(node.node_id,
                    node.outputs.front().pin_id, node.outputs.front().schema_id,
                    node.outputs.front().type_id, *value);
                continue;
            }
            if (node.language.kind == blueprint::LanguageNodeKind::kStateWrite) {
                const auto* cell = find_state_cell(*callable, node.language.state_id);
                if (cell == nullptr) return Result<LanguageInvocationResult>::Error(
                    language_error(ErrorCode::kFieldMissing,
                                   "state write references an undeclared cell"));
                if (node.inputs.empty()) return Result<LanguageInvocationResult>::Error(
                    language_error(ErrorCode::kFieldMissing, "state write has no input"));
                const auto& pin = node.inputs.front();
                auto value = context.get_data(node.node_id, pin.pin_id, pin.schema_id, pin.type_id);
                if (value.size() > cell->max_bytes) {
                    return Result<LanguageInvocationResult>::Error(language_error(
                        ErrorCode::kResourceExhausted,
                        "state write exceeds the declared cell byte budget"));
                }
                pending_state[state_address(context.run_id(), frame.state_path, node.language.state_id)] = std::move(value);
                continue;
            }
            if (node.language.kind == blueprint::LanguageNodeKind::kCall ||
                node.language.kind == blueprint::LanguageNodeKind::kInterfaceCall) {
                std::map<std::string, RunContext::DataPayload> child_inputs;
                for (const auto& pin : node.inputs) if (context.has_data(
                    node.node_id, pin.pin_id, pin.schema_id, pin.type_id)) {
                    child_inputs[pin.pin_id] = context.get_data(
                        node.node_id, pin.pin_id, pin.schema_id, pin.type_id);
                }
                auto child = make_frame(node.language.target_asset_id,
                    call_site_path + "/" + original_node_id, std::move(child_inputs));
                if (!child.ok()) return Result<LanguageInvocationResult>::Error(child.status());
                frame.waiting_call = &node;
                frame.pending_debug_node = std::move(node_guard);
                frames.push_back(std::move(child).value());
                continue;
            }
            const auto* executor = executors_.find_executor(node);
            if (executor == nullptr) return Result<LanguageInvocationResult>::Error(
                language_error(ErrorCode::kCapabilityMissing, "callable node executor is missing"));
            (*executor)(node, context);
        } catch (const std::exception& exception) {
            return Result<LanguageInvocationResult>::Error(
                language_error(ErrorCode::kTaskFailed, exception.what()));
        }
    }
    return Result<LanguageInvocationResult>::Error(language_error(ErrorCode::kRuntimeError, "call frame stack ended without a result"));
}

}  // namespace openocean::runtime
