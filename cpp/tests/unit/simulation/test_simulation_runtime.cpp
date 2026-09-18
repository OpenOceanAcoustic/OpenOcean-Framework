#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <filesystem>
#include <future>
#include <nlohmann/json.hpp>
#include <stdexcept>
#include <vector>

#include "openocean/cache/cache_store.hpp"
#include "openocean/contracts/field_binding.hpp"
#include "openocean/hashing/hash_builder.hpp"
#include "openocean/provenance/provenance_writer.hpp"
#include "openocean/runtime/blueprint_language_runtime.hpp"
#include "openocean/runtime/run_context.hpp"
#include "openocean/simulation/runtime.hpp"

namespace {

using namespace openocean;
using namespace openocean::simulation;

compiler::PlanPinContract event_pin(std::string id) {
    compiler::PlanPinContract pin;
    pin.pin_id = std::move(id);
    pin.kind = blueprint::PinKind::kEvent;
    pin.schema_id = "simulation.event.v1";
    pin.type_id = "simulation.EventPayload";
    return pin;
}

compiler::ExecutionPlan event_plan(bool fixed = false) {
    compiler::ExecutionPlan plan;
    plan.id = "simulation.plan.v2";
    plan.graph_id = "simulation.graph";
    plan.version = 2;
    plan.blueprint_digest = "blueprint-digest";
    plan.simulation.enabled = true;
    plan.simulation.limits.max_events = 32;
    plan.simulation.limits.max_pending_events = 32;
    if (fixed) {
        plan.simulation.limits.max_steps = 3;
        plan.simulation.time_domains.push_back(TimeDomainSpec{.id = "clock.fast",
                                                              .mode = TimeDomainMode::kFixedStep,
                                                              .start_time_ns = 0,
                                                              .step_ns = 10,
                                                              .priority = 2});
    } else {
        plan.simulation.time_domains.push_back(
            TimeDomainSpec{.id = "events", .mode = TimeDomainMode::kDiscreteEvent});
    }

    compiler::PlanNode first;
    first.node_id = "first";
    first.manifest_node_id = "test.event.first";
    first.plugin_id = "openocean.test";
    first.plugin_version = "1.0.0";
    first.configuration_digest = "first-config";
    first.inputs.push_back(event_pin("trigger"));
    first.outputs.push_back(event_pin("done"));
    first.execution.mode = fixed ? NodeExecutionMode::kFixedStep : NodeExecutionMode::kEventDriven;
    first.execution.time_domain_id = fixed ? "clock.fast" : "events";
    first.execution.priority = 2;
    plan.nodes.push_back(first);
    plan.topological_order.push_back(first.node_id);

    if (!fixed) {
        compiler::PlanNode second;
        second.node_id = "second";
        second.manifest_node_id = "test.event.second";
        second.plugin_id = "openocean.test";
        second.plugin_version = "1.0.0";
        second.configuration_digest = "second-config";
        second.inputs.push_back(event_pin("trigger"));
        second.execution.mode = NodeExecutionMode::kEventDriven;
        second.execution.time_domain_id = "events";
        plan.nodes.push_back(second);
        plan.topological_order.push_back(second.node_id);

        compiler::PlanEdge edge;
        edge.edge_id = "first-to-second";
        edge.from_node_id = "first";
        edge.from_pin_id = "done";
        edge.to_node_id = "second";
        edge.to_pin_id = "trigger";
        edge.kind = blueprint::EdgeKind::kEvent;
        plan.edges.push_back(std::move(edge));
    }
    return plan;
}

SimulationEvent start_event() {
    SimulationEvent event;
    event.event_id = "start";
    event.target_node_id = "first";
    event.target_pin_id = "trigger";
    event.time = SimTime::from_nanoseconds(5).value();
    return event;
}

compiler::ExecutionPlan hybrid_batch_initialization_plan() {
    compiler::ExecutionPlan plan;
    plan.id = "simulation.hybrid.plan";
    plan.graph_id = "simulation.hybrid.graph";
    plan.version = 4;
    plan.execution_model = blueprint::GraphExecutionModel::kHybridToken;
    plan.context_schema_version = 1;
    plan.simulation.enabled = true;
    plan.simulation.limits.max_events = 8;
    plan.simulation.limits.max_pending_events = 8;
    plan.simulation.time_domains.push_back(
        TimeDomainSpec{.id = "events", .mode = TimeDomainMode::kDiscreteEvent});

    auto exec_pin = [](std::string id) {
        compiler::PlanPinContract pin;
        pin.pin_id = std::move(id);
        pin.kind = blueprint::PinKind::kExec;
        return pin;
    };
    compiler::PlanNode entry;
    entry.node_id = "entry";
    entry.manifest_node_id = "Flow.Entry";
    entry.control.kind = blueprint::ControlNodeKind::kEntry;
    entry.outputs.push_back(exec_pin("out"));
    compiler::PlanNode action;
    action.node_id = "action";
    action.manifest_node_id = "Test.HybridInitialization";
    action.inputs.push_back(exec_pin("in"));
    action.outputs.push_back(exec_pin("out"));
    compiler::PlanNode done;
    done.node_id = "return";
    done.manifest_node_id = "Flow.Return";
    done.control.kind = blueprint::ControlNodeKind::kReturn;
    done.inputs.push_back(exec_pin("in"));
    plan.nodes = {entry, action, done};
    plan.topological_order = {"entry", "action", "return"};
    plan.control_flow.entry_node_id = "entry";
    plan.control_flow.successors = {
        {"entry-action", "entry", "out", "action", "in"},
        {"action-return", "action", "out", "return", "in"},
    };
    for (const auto& successor : plan.control_flow.successors) {
        compiler::PlanEdge edge;
        edge.edge_id = successor.edge_id;
        edge.from_node_id = successor.source_node_id;
        edge.from_pin_id = successor.source_pin_id;
        edge.to_node_id = successor.target_node_id;
        edge.to_pin_id = successor.target_pin_id;
        edge.kind = blueprint::EdgeKind::kExec;
        plan.edges.push_back(std::move(edge));
    }
    return plan;
}

hashing::Digest state_digest(std::uint8_t value) {
    hashing::HashBuilder builder;
    builder.update(&value, 1);
    return builder.finalize();
}

class PausingCounter final : public StatefulExecutor {
public:
    PausingCounter(bool pause_first, std::uint8_t* finalized)
        : pause_first_(pause_first), finalized_(finalized) {}

    Result<ActivationResult> activate(const SimulationEvent& event,
                                      runtime::RunContext& context) override {
        ++count_;
        if (pause_first_ && count_ == 1) context.request_pause("checkpoint test");
        ActivationResult result;
        result.state_digest = ::state_digest(count_);
        if (count_ < 2) {
            auto next = event;
            next.event_id = "counter." + std::to_string(count_ + 1);
            next.sequence = 0;
            next.time = event.time.checked_add(1).value();
            result.emitted_events.push_back(std::move(next));
        }
        return Result<ActivationResult>::Ok(std::move(result));
    }

    hashing::Digest state_digest() const override { return ::state_digest(count_); }
    Result<StateCheckpointPayload> checkpoint() const override {
        std::vector<std::uint8_t> bytes{count_};
        return Result<StateCheckpointPayload>::Ok(
            {"test.counter.v1", 1, bytes, ::state_digest(count_)});
    }
    Status restore(const StateCheckpointPayload& payload) override {
        auto status = payload.validate();
        if (!status.ok()) return status;
        count_ = payload.bytes.front();
        return Status::Ok();
    }
    Status finalize() override {
        if (finalized_ != nullptr) *finalized_ = count_;
        return Status::Ok();
    }

private:
    bool pause_first_ = false;
    std::uint8_t* finalized_ = nullptr;
    std::uint8_t count_ = 0;
};

}  // namespace

TEST_CASE("simulation runtime routes event edges through registered executors",
          "[simulation][runtime]") {
    runtime::NodeExecutorRegistry registry;
    std::vector<std::string> activated;
    REQUIRE(registry.register_executor("test.event.first",
                                       [&](const compiler::PlanNode& node, runtime::RunContext&) {
                                           activated.push_back(node.node_id);
                                       }));
    REQUIRE(registry.register_executor("test.event.second",
                                       [&](const compiler::PlanNode& node, runtime::RunContext&) {
                                           activated.push_back(node.node_id);
                                       }));
    runtime::RunContext context("sim-run", "event-flow");
    SimulationRuntime runtime;
    runtime.set_node_executor_registry(&registry);
    SimulationRunOptions options;
    options.initial_events.push_back(start_event());

    const auto result = runtime.execute(event_plan(), context, options);
    INFO(result.status.message());
    REQUIRE(result.status.ok());
    CHECK(result.execution.all_succeeded);
    CHECK(result.simulation.processed_events == 2);
    CHECK(activated == std::vector<std::string>{"first", "second"});
}

TEST_CASE("simulation runtime preserves hybrid token semantics for batch initialization",
          "[simulation][hybrid]") {
    auto plan = hybrid_batch_initialization_plan();
    runtime::RunContext context("simulation-hybrid", "hybrid simulation");
    runtime::NodeExecutorRegistry registry;
    std::size_t action_count = 0;
    REQUIRE(registry.register_executor(
        "Test.HybridInitialization",
        [&](const compiler::PlanNode&, runtime::RunContext&) { ++action_count; }));

    SimulationRuntime runtime;
    runtime.set_node_executor_registry(&registry);
    const auto result = runtime.execute(plan, context);
    INFO(result.status.message());
    REQUIRE(result.status.ok());
    REQUIRE(result.execution.all_succeeded);
    CHECK(action_count == 1);
}

TEST_CASE("scheduled activation reuses DAG declarative input materialization",
          "[simulation][runtime][mapping]") {
    auto plan = event_plan();
    plan.nodes.erase(plan.nodes.begin() + 1);
    plan.topological_order = {"source", "first"};
    plan.edges.clear();

    compiler::PlanNode source;
    source.node_id = "source";
    source.manifest_node_id = "test.batch.source";
    source.configuration_digest = "source-config";
    compiler::PlanPinContract source_output;
    source_output.pin_id = "out";
    source_output.schema_id = "test.source.v1";
    source_output.type_id = "json";
    source.outputs.push_back(source_output);
    plan.nodes.insert(plan.nodes.begin(), source);

    auto& target = plan.nodes.back();
    compiler::PlanPinContract data_input;
    data_input.pin_id = "config";
    data_input.schema_id = "test.target.v1";
    data_input.type_id = "json";
    target.inputs.push_back(data_input);

    compiler::PlanEdge data_edge;
    data_edge.edge_id = "source-to-event-config";
    data_edge.from_node_id = "source";
    data_edge.from_pin_id = "out";
    data_edge.to_node_id = "first";
    data_edge.to_pin_id = "config";
    data_edge.kind = blueprint::EdgeKind::kData;
    data_edge.schema_id = "test.source.v1";
    data_edge.from_type_id = "json";
    data_edge.to_type_id = "json";
    data_edge.connection.resolution = compiler::PlanConnectionResolution::kDeclarativeMapping;
    data_edge.connection.upstream_schema_id = "test.source.v1";
    data_edge.connection.downstream_schema_id = "test.target.v1";
    contracts::FieldBinding binding;
    binding.target_field = "frequency";
    binding.source = contracts::BindingSource::upstream_field("source", "value");
    data_edge.connection.field_bindings.push_back(std::move(binding));
    plan.edges.push_back(std::move(data_edge));

    runtime::NodeExecutorRegistry registry;
    REQUIRE(registry.register_executor("test.batch.source", [](const compiler::PlanNode& node,
                                                               runtime::RunContext& context) {
        const auto text = nlohmann::json{{"value", 125.0}}.dump();
        context.put_data(node.node_id, "out", "test.source.v1", "json", {text.begin(), text.end()});
    }));
    double observed = 0.0;
    REQUIRE(registry.register_executor(
        "test.event.first", [&](const compiler::PlanNode& node, runtime::RunContext& context) {
            const auto bytes = context.get_data(node.node_id, "config", "test.target.v1", "json");
            observed = nlohmann::json::parse(std::string(bytes.begin(), bytes.end()))
                           .at("frequency")
                           .get<double>();
        }));

    runtime::RunContext context("mapped-run", "mapped-simulation");
    SimulationRuntime runtime;
    runtime.set_node_executor_registry(&registry);
    SimulationRunOptions options;
    options.initial_events.push_back(start_event());
    const auto result = runtime.execute(plan, context, options);
    INFO(result.status.message());
    REQUIRE(result.status.ok());
    CHECK(observed == 125.0);
}

TEST_CASE("fixed-step domain activates only its member node to the explicit horizon",
          "[simulation][runtime][clock]") {
    runtime::NodeExecutorRegistry registry;
    std::size_t count = 0;
    REQUIRE(registry.register_executor(
        "test.event.first", [&](const compiler::PlanNode&, runtime::RunContext&) { ++count; }));
    runtime::RunContext context("clock-run", "clock-flow");
    SimulationRuntime runtime;
    runtime.set_node_executor_registry(&registry);
    const auto result = runtime.execute(event_plan(true), context);
    REQUIRE(result.status.ok());
    CHECK(result.simulation.processed_events == 3);
    CHECK(result.simulation.current_time_ns == 20);
    CHECK(count == 3);
}

TEST_CASE("simulation pause persists pending queue at an activation boundary",
          "[simulation][runtime][checkpoint]") {
    runtime::NodeExecutorRegistry registry;
    REQUIRE(registry.register_executor("test.event.first",
                                       [](const compiler::PlanNode&, runtime::RunContext&) {}));
    REQUIRE(registry.register_executor("test.event.second",
                                       [](const compiler::PlanNode&, runtime::RunContext&) {}));
    runtime::RunContext context("paused-run", "event-flow");
    context.request_pause("test boundary");
    const auto path = std::filesystem::temp_directory_path() / "openocean-pbe04-paused.oockpt";
    std::filesystem::remove(path);
    SimulationRunOptions options;
    options.initial_events.push_back(start_event());
    options.checkpoint_path = path;
    options.version_lock_digest = "version-lock";
    SimulationRuntime runtime;
    runtime.set_node_executor_registry(&registry);

    const auto result = runtime.execute(event_plan(), context, options);
    INFO(result.status.message());
    REQUIRE(result.status.ok());
    CHECK(result.simulation.state == SimulationRunState::kPaused);
    REQUIRE(std::filesystem::exists(path));
    auto checkpoint = read_simulation_checkpoint(path);
    REQUIRE(checkpoint.ok());
    CHECK(checkpoint.value().pending_events.size() == 1);
    CHECK(checkpoint.value().pending_events.front().event_id == "start");
}

TEST_CASE("live external input is bounded durable and closes deterministically",
          "[simulation][runtime][external-events]") {
    runtime::NodeExecutorRegistry registry;
    std::size_t activations = 0;
    REQUIRE(registry.register_executor(
        "test.event.first",
        [&](const compiler::PlanNode&, runtime::RunContext&) { ++activations; }));
    REQUIRE(registry.register_executor("test.event.second",
                                       [](const compiler::PlanNode&, runtime::RunContext&) {}));
    runtime::RunContext context("live-run", "live-events");
    SimulationRuntime runtime;
    runtime.set_node_executor_registry(&registry);
    const auto log_path = std::filesystem::temp_directory_path() / "openocean-pbe04-live.ooevents";
    std::filesystem::remove(log_path);
    SimulationRunOptions options;
    options.external_event_mode = ExternalEventMode::kLiveRecord;
    options.external_event_log_path = log_path;
    options.external_event_control = std::make_shared<SimulationEventControl>(1);

    auto event = start_event();
    REQUIRE(options.external_event_control->submit(event).ok());
    CHECK_FALSE(options.external_event_control->submit(event).ok());
    auto future = std::async(std::launch::async,
                             [&] { return runtime.execute(event_plan(), context, options); });
    options.external_event_control->close();
    const auto result = future.get();
    REQUIRE(result.status.ok());
    CHECK(result.simulation.processed_events == 2);
    CHECK(activations == 1);
    auto log = read_external_event_log(log_path);
    REQUIRE(log.ok());
    REQUIRE(log.value().records.size() == 1);
    CHECK(log.value().records.front().event.external);
}

TEST_CASE("stateless simulation cache key includes event time and payload identity",
          "[simulation][runtime][cache]") {
    const auto root = std::filesystem::temp_directory_path() / "openocean-pbe04-activation-cache";
    std::filesystem::remove_all(root);
    cache::FileCacheStore store(root.string());
    runtime::NodeExecutorRegistry registry;
    std::size_t activations = 0;
    REQUIRE(registry.register_executor(
        "test.event.first", [&](const compiler::PlanNode& node, runtime::RunContext& context) {
            ++activations;
            context.put_data(node.node_id, "done", "simulation.event.v1",
                             "simulation.EventPayload", {42});
        }));
    REQUIRE(registry.register_executor("test.event.second",
                                       [](const compiler::PlanNode&, runtime::RunContext&) {}));
    SimulationRuntime runtime;
    runtime.set_node_executor_registry(&registry);
    auto plan = event_plan();

    auto run_once = [&](std::int64_t time_ns) {
        runtime::RunContext context("cache-run", "cache-flow");
        context.set_cache_store(&store);
        SimulationRunOptions options;
        auto event = start_event();
        event.time = SimTime::from_nanoseconds(time_ns).value();
        options.initial_events.push_back(std::move(event));
        return runtime.execute(plan, context, options);
    };
    const auto first = run_once(5);
    INFO(first.status.message());
    REQUIRE(first.status.ok());
    REQUIRE(run_once(5).status.ok());
    CHECK(activations == 1);
    REQUIRE(run_once(6).status.ok());
    CHECK(activations == 2);
}

TEST_CASE("stateful checkpoint resume matches uninterrupted final state",
          "[simulation][runtime][checkpoint][stateful]") {
    auto plan = event_plan();
    plan.nodes.resize(1);
    plan.edges.clear();
    plan.topological_order = {"first"};
    auto& node = plan.nodes.front();
    node.execution.stateful = true;
    node.execution.deterministic = true;
    node.execution.checkpoint_capable = true;
    node.execution.state_digest_capable = true;
    node.execution.cache_policy = StateCachePolicy::kDisabled;
    const auto checkpoint_path =
        std::filesystem::temp_directory_path() / "openocean-pbe04-stateful.oockpt";
    std::filesystem::remove(checkpoint_path);

    std::uint8_t paused_count = 0;
    StatefulExecutorFactoryRegistry pausing_registry;
    REQUIRE(
        pausing_registry
            .register_factory("test.event.first",
                              [&] { return std::make_unique<PausingCounter>(true, &paused_count); })
            .ok());
    runtime::NodeExecutorRegistry unused_registry;
    REQUIRE(unused_registry.register_executor(
        "test.event.first", [](const compiler::PlanNode&, runtime::RunContext&) {}));
    SimulationRuntime first_runtime;
    first_runtime.set_node_executor_registry(&unused_registry);
    first_runtime.set_stateful_executor_registry(&pausing_registry);
    runtime::RunContext first_context("checkpoint-run", "stateful");
    SimulationRunOptions first_options;
    first_options.initial_events.push_back(start_event());
    first_options.checkpoint_path = checkpoint_path;
    first_options.version_lock_digest = "version-lock";
    const auto paused = first_runtime.execute(plan, first_context, first_options);
    REQUIRE(paused.status.ok());
    CHECK(paused.simulation.state == SimulationRunState::kPaused);
    CHECK(paused_count == 1);

    std::uint8_t resumed_count = 0;
    StatefulExecutorFactoryRegistry resume_registry;
    REQUIRE(resume_registry
                .register_factory(
                    "test.event.first",
                    [&] { return std::make_unique<PausingCounter>(false, &resumed_count); })
                .ok());
    SimulationRuntime resumed_runtime;
    resumed_runtime.set_node_executor_registry(&unused_registry);
    resumed_runtime.set_stateful_executor_registry(&resume_registry);
    runtime::RunContext resumed_context("checkpoint-run", "stateful");
    SimulationRunOptions resume_options;
    resume_options.resume_checkpoint_path = checkpoint_path;
    resume_options.version_lock_digest = "version-lock";
    const auto resumed = resumed_runtime.execute(plan, resumed_context, resume_options);
    REQUIRE(resumed.status.ok());
    CHECK(resumed.simulation.state == SimulationRunState::kCompleted);
    CHECK(resumed_count == 2);
}

TEST_CASE("failed activation writes an auditable failed simulation snapshot",
          "[simulation][runtime][snapshot][defensive]") {
    runtime::NodeExecutorRegistry registry;
    REQUIRE(registry.register_executor("test.event.first",
                                       [](const compiler::PlanNode&, runtime::RunContext&) {
                                           throw std::runtime_error("injected activation failure");
                                       }));
    REQUIRE(registry.register_executor("test.event.second",
                                       [](const compiler::PlanNode&, runtime::RunContext&) {}));
    const auto path =
        std::filesystem::temp_directory_path() / "openocean-pbe04-failed.snapshot.json";
    std::filesystem::remove(path);
    runtime::RunContext context("failed-run", "failed-simulation");
    context.set_run_snapshot_path(path);
    SimulationRunOptions options;
    options.initial_events.push_back(start_event());
    SimulationRuntime runtime;
    runtime.set_node_executor_registry(&registry);
    const auto result = runtime.execute(event_plan(), context, options);
    REQUIRE_FALSE(result.status.ok());
    CHECK(result.simulation.state == SimulationRunState::kFailed);
    provenance::ProvenanceWriter writer;
    auto snapshot = writer.read_json(path);
    REQUIRE(snapshot.ok());
    CHECK(snapshot.value().metadata.outcome == provenance::RunOutcome::kFailed);
    const auto failed = std::find_if(snapshot.value().nodes.begin(), snapshot.value().nodes.end(),
                                     [](const auto& node) { return node.node_id == "first"; });
    REQUIRE(failed != snapshot.value().nodes.end());
    CHECK(failed->failed);
    REQUIRE(snapshot.value().simulation.has_value());
    CHECK(snapshot.value().simulation->state == "failed");
}

TEST_CASE("external event replay is identical across one hundred executions",
          "[simulation][runtime][replay][certification]") {
    const auto log_path =
        std::filesystem::temp_directory_path() / "openocean-pbe04-replay-100.ooevents";
    std::filesystem::remove(log_path);
    ExternalEventLogWriter writer(log_path);
    for (std::uint64_t index = 0; index < 3; ++index) {
        auto event = start_event();
        event.event_id = "external." + std::to_string(index);
        event.sequence = 100 + index;
        event.external = true;
        event.payload = {static_cast<std::uint8_t>(10 + index)};
        hashing::HashBuilder payload_hash;
        payload_hash.update(event.payload.data(), event.payload.size());
        event.payload_digest = payload_hash.finalize().to_hex();
        REQUIRE(writer.append(event).ok());
    }

    std::string reference_digest;
    for (std::size_t iteration = 0; iteration < 100; ++iteration) {
        std::vector<std::string> activations;
        runtime::NodeExecutorRegistry registry;
        REQUIRE(registry.register_executor(
            "test.event.first", [&](const compiler::PlanNode& node, runtime::RunContext& context) {
                const auto bytes = context.get_data(node.node_id, "trigger", "simulation.event.v1",
                                                    "simulation.EventPayload");
                activations.push_back(node.node_id + ":" +
                                      std::to_string(bytes.empty() ? 0 : bytes.front()));
            }));
        REQUIRE(registry.register_executor(
            "test.event.second", [&](const compiler::PlanNode& node, runtime::RunContext& context) {
                const auto bytes = context.get_data(node.node_id, "trigger", "simulation.event.v1",
                                                    "simulation.EventPayload");
                activations.push_back(node.node_id + ":" +
                                      std::to_string(bytes.empty() ? 0 : bytes.front()));
            }));
        std::vector<std::string> event_order;
        runtime::RunContext context("replay-" + std::to_string(iteration), "replay");
        context.set_event_sink([&](const runtime::ExecutionEvent& event) {
            if (event.type == runtime::ExecutionEvent::Type::kTaskStarted) {
                event_order.push_back(event.node_id + ":" + event.message);
            }
        });
        SimulationRuntime runtime;
        runtime.set_node_executor_registry(&registry);
        SimulationRunOptions options;
        options.external_event_mode = ExternalEventMode::kReplay;
        options.external_event_log_path = log_path;
        const auto result = runtime.execute(event_plan(), context, options);
        INFO("iteration=" << iteration << "; " << result.status.message());
        REQUIRE(result.status.ok());
        REQUIRE(result.simulation.processed_events == 6);

        hashing::HashBuilder digest;
        for (const auto& value : event_order) digest.update(value);
        for (const auto& value : activations) digest.update(value);
        digest.update(std::to_string(result.simulation.processed_events));
        digest.update(std::to_string(result.simulation.current_time_ns.value_or(-1)));
        const auto actual = digest.finalize().to_hex();
        if (iteration == 0) reference_digest = actual;
        CHECK(actual == reference_digest);
    }
}

TEST_CASE("simulation event invokes a statically bound Blueprint event handler",
          "[simulation][language][event]") {
    auto plan = event_plan();
    plan.nodes.resize(1);
    plan.edges.clear();
    plan.topological_order = {"first"};
    auto& call = plan.nodes.front();
    call.language.kind = blueprint::LanguageNodeKind::kInterfaceCall;
    call.language.interface_asset_id = "iface";
    call.language.method_id = "on_event";
    call.language.target_asset_id = "handler";
    call.execution.cache_policy = StateCachePolicy::kDisabled;
    call.outputs.push_back(event_pin("done"));
    plan.language.root_asset_id = "root";
    plan.language.digest = "language";
    auto handler = compiler::CompiledCallable{};
    handler.asset_id = "handler";
    handler.asset_digest = "handler-digest";
    handler.signature.kind = blueprint::CallableKind::kEventHandler;
    handler.signature.signature_id = "on_event";
    compiler::PlanNode entry;
    entry.node_id = "entry";
    entry.manifest_node_id = "Builtin.Language";
    entry.language.kind = blueprint::LanguageNodeKind::kEventEntry;
    entry.outputs.push_back(event_pin("trigger"));
    entry.outputs.back().kind = blueprint::PinKind::kData;
    compiler::PlanNode ret;
    ret.node_id = "return";
    ret.manifest_node_id = "Builtin.Language";
    ret.language.kind = blueprint::LanguageNodeKind::kReturn;
    ret.inputs.push_back(event_pin("done"));
    ret.inputs.back().kind = blueprint::PinKind::kData;
    compiler::PlanEdge pass;
    pass.edge_id = "pass";
    pass.from_node_id = "entry";
    pass.from_pin_id = "trigger";
    pass.to_node_id = "return";
    pass.to_pin_id = "done";
    pass.kind = blueprint::EdgeKind::kData;
    pass.schema_id = "simulation.event.v1";
    pass.from_type_id = "simulation.EventPayload";
    pass.to_type_id = "simulation.EventPayload";
    pass.connection.upstream_schema_id = "simulation.event.v1";
    pass.connection.downstream_schema_id = "simulation.event.v1";
    pass.connection.resolution = compiler::PlanConnectionResolution::kDirectBinding;
    handler.nodes = {entry, ret};
    handler.edges = {pass};
    handler.topological_order = {"entry", "return"};
    plan.language.callables.push_back(handler);

    runtime::NodeExecutorRegistry registry;
    runtime::LanguageStateStore state;
    runtime::BlueprintLanguageRuntime language(plan.language, registry, nullptr, state);
    runtime::RunContext context("event-language", "event-language");
    SimulationRuntime runtime;
    runtime.set_node_executor_registry(&registry);
    runtime.set_blueprint_language_runtime(&language);
    auto event = start_event();
    event.payload = {42};
    hashing::HashBuilder digest;
    digest.update(event.payload.data(), event.payload.size());
    event.payload_digest = digest.finalize().to_hex();
    SimulationRunOptions options;
    options.initial_events.push_back(event);
    const auto result = runtime.execute(plan, context, options);
    INFO(result.status.message());
    REQUIRE(result.status.ok());
    CHECK(result.simulation.processed_events == 1);
}

TEST_CASE("Stateful factories preserve plugin and version identity for identical manifests",
          "[simulation][structured]") {
    StatefulExecutorFactoryRegistry factories;
    std::uint8_t finalized = 0;
    int first_calls = 0, second_calls = 0;
    const auto first = runtime::ExecutorKey::qualified("plugin.one", "1.0.0", "Counter");
    const auto second = runtime::ExecutorKey::qualified("plugin.two", "2.0.0", "Counter");
    REQUIRE(factories
                .register_factory(first,
                                  [&] {
                                      ++first_calls;
                                      return std::make_unique<PausingCounter>(false, &finalized);
                                  })
                .ok());
    REQUIRE(factories
                .register_factory(second,
                                  [&] {
                                      ++second_calls;
                                      return std::make_unique<PausingCounter>(false, &finalized);
                                  })
                .ok());
    REQUIRE(factories.create(first).ok());
    CHECK(first_calls == 1);
    CHECK(second_calls == 0);
    REQUIRE(factories.create(second).ok());
    CHECK(first_calls == 1);
    CHECK(second_calls == 1);
}

TEST_CASE("Stateful factory rejects malformed lookup identities without running factories",
          "[simulation][structured]") {
    StatefulExecutorFactoryRegistry factories;
    std::uint8_t finalized = 0;
    int calls = 0;
    REQUIRE(factories
                .register_factory("Counter",
                                  [&] {
                                      ++calls;
                                      return std::make_unique<PausingCounter>(false, &finalized);
                                  })
                .ok());
    CHECK_FALSE(factories.create("").ok());
    CHECK_FALSE(factories.create(std::string("bad\0node", 8)).ok());
    runtime::ExecutorKey partial;
    partial.plugin_version = contracts::PluginVersion("1.0.0");
    partial.manifest_node_id = contracts::ManifestNodeId("Counter");
    CHECK_FALSE(factories.create(partial).ok());
    CHECK(calls == 0);
    REQUIRE(factories.create("Counter").ok());
    CHECK(calls == 1);
}
