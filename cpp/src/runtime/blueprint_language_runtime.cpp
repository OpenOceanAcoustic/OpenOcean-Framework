#include "openocean/runtime/blueprint_language_runtime.hpp"

#include "openocean/hashing/hash_builder.hpp"
#include "openocean/cache/fingerprint.hpp"
#include "openocean/cache/cache_store.hpp"
#include "openocean/debug/watch_capture.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>

namespace openocean::runtime {
namespace {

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
    std::string_view call_site_path,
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
        const auto address = std::string(call_site_path) + "/" + watch.state_id;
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
                                   std::to_string(invocation_counters_[call_site_path]++);
                    hit.outputs = std::move(outputs).value();
                    hit.state_digest = state_store_.digest();
                    return Result<LanguageInvocationResult>::Ok(std::move(hit));
                }
            }
        }
    }
    std::map<std::string, RunContext::DataPayload> pending;
    auto result = invoke_frame(callable_asset_id, std::move(call_site_path),
                               std::move(inputs), context, pending, 0);
    if (!result.ok()) {
        if (auto controller = context.debug_controller()) {
            debug::DebugBoundary boundary;
            boundary.kind = debug::DebugBoundaryKind::kStateRollback;
            (void)controller->on_boundary(std::move(boundary));
        }
        return result;
    }
    auto committed = state_store_.commit(pending);
    if (!committed.ok()) return Result<LanguageInvocationResult>::Error(committed);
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
    std::string_view callable_asset_id, std::string call_site_path,
    std::map<std::string, RunContext::DataPayload> inputs, RunContext& context,
    std::map<std::string, RunContext::DataPayload>& pending_state, std::size_t depth) {
    if (depth >= 64) return Result<LanguageInvocationResult>::Error(
        language_error(ErrorCode::kResourceExhausted, "language call depth exceeds 64"));
    const auto* callable = find_callable(program_, callable_asset_id);
    if (callable == nullptr) return Result<LanguageInvocationResult>::Error(
        language_error(ErrorCode::kMissingDependency, "compiled callable is missing"));
    const auto invocation = invocation_counters_[call_site_path]++;
    const auto frame_id = call_site_path + "#" + std::to_string(invocation);
    auto debug_controller = context.debug_controller();
    DebugFrameGuard frame_guard(debug_controller, {
        .frame_id=frame_id,.asset_id=callable->asset_id,.asset_digest=callable->asset_digest,
        .call_site_path=call_site_path,.current_node_id={}});
    if (debug_controller) {
        debug::DebugBoundary boundary;
        boundary.kind = debug::DebugBoundaryKind::kCallableEnter;
        boundary.asset_id = callable->asset_id;
        boundary.call_site_path = call_site_path;
        const auto status = debug_controller->on_boundary(std::move(boundary));
        if (!status.ok()) return Result<LanguageInvocationResult>::Error(status);
    }

    compiler::ExecutionPlan local;
    local.id = "language." + callable->asset_id;
    local.graph_id = callable->asset_id;
    local.version = 3;
    local.nodes = callable->nodes;
    local.edges = callable->edges;
    local.topological_order = callable->topological_order;
    for (auto& node : local.nodes) node.node_id = frame_id + "::" + node.node_id;
    for (auto& edge : local.edges) {
        edge.from_node_id = frame_id + "::" + edge.from_node_id;
        edge.to_node_id = frame_id + "::" + edge.to_node_id;
    }
    for (auto& id : local.topological_order) id = frame_id + "::" + id;

    LanguageInvocationResult output;
    output.frame_id = frame_id;
    for (const auto& node_id : local.topological_order) {
        const auto found = std::find_if(local.nodes.begin(), local.nodes.end(),
                                        [&](const auto& node) { return node.node_id == node_id; });
        if (found == local.nodes.end()) return Result<LanguageInvocationResult>::Error(
            language_error(ErrorCode::kCacheCorrupt, "callable topological order is invalid"));
        const auto& node = *found;
        const auto original_node_id = node.node_id.substr(frame_id.size() + 2);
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
                *callable, node, call_site_path, pending_state, state_store_, *debug_controller);
            if (!state_captured.ok()) return Result<LanguageInvocationResult>::Error(state_captured);
            const auto status = debug_controller->on_boundary(node_boundary);
            if (!status.ok()) return Result<LanguageInvocationResult>::Error(status);
        }
        DebugNodeGuard node_guard(debug_controller, std::move(node_boundary),
                                  std::move(debug_node), context);
        try {
            if (node.language.kind == blueprint::LanguageNodeKind::kEntry ||
                node.language.kind == blueprint::LanguageNodeKind::kEventEntry) {
                for (const auto& pin : node.outputs) {
                    const auto value = inputs.find(pin.pin_id);
                    if (value != inputs.end()) context.put_data(node.node_id, pin.pin_id,
                        pin.schema_id, pin.type_id, value->second);
                }
                continue;
            }
            auto materialized = materialize_plan_node_inputs(local, node, context, adapters_);
            if (!materialized.ok()) return Result<LanguageInvocationResult>::Error(materialized);
            if (node.language.kind == blueprint::LanguageNodeKind::kReturn) {
                for (const auto& pin : node.inputs) if (context.has_data(
                    node.node_id, pin.pin_id, pin.schema_id, pin.type_id)) {
                    output.outputs[pin.pin_id] = context.get_data(
                        node.node_id, pin.pin_id, pin.schema_id, pin.type_id);
                }
                continue;
            }
            if (node.language.kind == blueprint::LanguageNodeKind::kStateRead) {
                const auto* cell = find_state_cell(*callable, node.language.state_id);
                if (cell == nullptr) return Result<LanguageInvocationResult>::Error(
                    language_error(ErrorCode::kFieldMissing,
                                   "state read references an undeclared cell"));
                const auto address = call_site_path + "/" + node.language.state_id;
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
                pending_state[call_site_path + "/" + node.language.state_id] = std::move(value);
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
                auto child = invoke_frame(node.language.target_asset_id,
                    call_site_path + "/" + node.node_id.substr(frame_id.size() + 2),
                    std::move(child_inputs), context, pending_state, depth + 1);
                if (!child.ok()) return child;
                for (const auto& pin : node.outputs) {
                    const auto value = child.value().outputs.find(pin.pin_id);
                    if (value != child.value().outputs.end()) context.put_data(
                        node.node_id, pin.pin_id, pin.schema_id, pin.type_id, value->second);
                }
                continue;
            }
            const auto* executor = executors_.find_executor(node.manifest_node_id);
            if (executor == nullptr) return Result<LanguageInvocationResult>::Error(
                language_error(ErrorCode::kCapabilityMissing, "callable node executor is missing"));
            (*executor)(node, context);
        } catch (const std::exception& exception) {
            return Result<LanguageInvocationResult>::Error(
                language_error(ErrorCode::kTaskFailed, exception.what()));
        }
    }
    return Result<LanguageInvocationResult>::Ok(std::move(output));
}

}  // namespace openocean::runtime
