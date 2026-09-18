#include <algorithm>
#include <array>
#include <charconv>
#include <cstdio>
#include <fstream>
#include <iostream>
#include <thread>

#include "fixture.hpp"
#include "openocean/app/openocean_engine.hpp"
#include "openocean/hashing/hash_builder.hpp"
#include "openocean/identity/semantic_value.hpp"
#include "openocean/nodes/builtin_nodes.hpp"
#include "openocean/provenance/provenance_writer.hpp"
#ifndef OO_GIT_COMMIT
#define OO_GIT_COMMIT "unknown"
#endif
#ifndef OO_BUILD_CONFIGURATION
#define OO_BUILD_CONFIGURATION "unknown"
#endif
namespace {
using namespace openocean;
using Json = nlohmann::ordered_json;
namespace fs = std::filesystem;
using namespace std::chrono_literals;
void check(bool ok, const std::string& message) {
    if (!ok) throw std::runtime_error(message);
}
template <class T>
T require(Result<T> result) {
    if (!result.ok())
        throw std::runtime_error(result.status().message() +
                                 (result.status().field_path().empty()
                                      ? std::string{}
                                      : " [" + result.status().field_path() + "]"));
    return std::move(result).value();
}
void require(const Status& result) {
    check(result.ok(), result.message() +
                           (result.field_path().empty() ? std::string{}
                                                        : " [" + result.field_path() + "]"));
}
std::string digest(const Json& value) {
    return require(identity::fingerprint_value("openocean.acceptance.semantic.v3", value)).to_hex();
}
template <class T>
T decimal_argument(const std::string& text) {
    T value{};
    const auto parsed = std::from_chars(text.data(), text.data() + text.size(), value);
    check(parsed.ec == std::errc{} && parsed.ptr == text.data() + text.size(),
          "argument must be a complete in-range decimal integer");
    return value;
}
std::string file_digest(const fs::path& path) {
    if (fs::is_directory(path)) {
        std::map<std::string, std::string> files;
        for (const auto& entry : fs::recursive_directory_iterator(path))
            if (entry.is_regular_file())
                files[entry.path().lexically_relative(path).generic_string()] =
                    file_digest(entry.path());
        return digest(Json(files));
    }
    std::ifstream in(path, std::ios::binary);
    check(in.good(), "cannot read " + path.string());
    hashing::HashBuilder hash;
    std::array<char, 65536> buffer{};
    while (in.read(buffer.data(), static_cast<std::streamsize>(buffer.size())) || in.gcount()) {
        hash.update(buffer.data(), static_cast<std::size_t>(in.gcount()));
    }
    check(in.eof() && !in.bad(), "incomplete read of " + path.string());
    return hash.finalize().to_hex();
}
Json observation(const resource::ResourceObservation& o) {
    return {{"active_runs", o.active_runs},
            {"workers", o.active_process_workers + o.idle_process_workers},
            {"worker_leases", o.active_worker_leases},
            {"shared_bytes", o.shared_bytes},
            {"shared_allocations", o.shared_allocations},
            {"quiescent", o.quiescent()}};
}
project::AssetId asset_id(int id) {
    return require(
        project::AssetId::parse("77777777-7777-4777-8777-" + std::to_string(100000000000LL + id)));
}
blueprint::Edge link(std::string id, std::string from, std::string output, std::string to,
                     std::string input) {
    blueprint::Edge e;
    e.id = std::move(id);
    e.from_node_id = std::move(from);
    e.from_pin_id = std::move(output);
    e.to_node_id = std::move(to);
    e.to_pin_id = std::move(input);
    return e;
}
struct Workload {
    app::OpenOceanEngine& engine;
    fs::path root;
    std::string project_id;
    blueprint::Node prototype;
    Json locks;
    Workload(app::OpenOceanEngine& e, fs::path r, const fs::path& worker)
        : engine(e), root(std::move(r)) {
        auto spec = acceptance::package(worker);
        check(spec.plugin.ok(), "reference plugin specification invalid");
        spec.plugin.package_spec = plugin::plugin_package_spec_to_json(spec);
        auto package = require(plugin::build_apkg_package(spec.plugin, root / "reference.apkg"));
        require(engine.install_plugin(package.package_root));
        locks = {{"plugin_id", acceptance::plugin_id},
                 {"version", "1.0.0"},
                 {"worker_digest", file_digest(worker)},
                 {"package_digest", file_digest(package.package_root)}};
        require(engine.create_session("template"));
        auto templates = require(engine.list_blueprint_node_templates());
        auto t = std::find_if(templates.begin(), templates.end(), [](const auto& item) {
            return item.manifest_node_id == acceptance::node_id;
        });
        check(t != templates.end(), "reference node template missing");
        app::CreateNodeFromTemplateRequest create;
        create.session_id = "template";
        create.template_id = t->node_template_id;
        auto mutation = require(engine.create_node_from_template(create));
        auto document = require(blueprint::BlueprintDocument::from_json(
            require(engine.export_blueprint_document_json("template"))));
        prototype = *document.graph.find_node(mutation.created_node_id);
        prototype.id = "worker";
        require(engine.close_session("template"));
        project_id = require(engine.create_project(root / "project", "Acceptance")).project_id;
        auto leaf = callable(1, prototype);
        store(leaf);
        auto middle = callable(2, call_node(1));
        middle.dependencies = {{leaf.asset_id, "function_blueprint", leaf.document.content_digest}};
        store(middle);
        locks["assets"] = {{leaf.asset_id.value(), leaf.document.content_digest},
                           {middle.asset_id.value(), middle.document.content_digest}};
        for (int index = 0; index < 5; ++index) {
            blueprint::Graph graph;
            graph.id = "acceptance-root-" + std::to_string(index);
            auto call = call_node(2);
            call.id = "call";
            check(graph.add_node(call), "root call creation");
            project::BlueprintAsset asset;
            asset.asset_id = asset_id(10 + index);
            asset.display_name = graph.id;
            asset.document = require(blueprint::BlueprintDocument::from_graph(graph));
            asset.document.node_payloads["call"] = payload("success", index, 0, 0);
            require(asset.document.refresh_content_digest());
            asset.dependencies = {
                {middle.asset_id, "function_blueprint", middle.document.content_digest}};
            store(asset);
            require(engine.create_session(session(index)));
            require(engine.bind_session_to_asset(session(index), project_id, asset.asset_id));
        }
    }
    static std::string session(int i) { return "session-" + std::to_string(i); }
    static Json payload(std::string mode, int i, int delay, std::size_t bytes) {
        return {{"lhs", 10 + i},
                {"rhs", 20},
                {"mode", std::move(mode)},
                {"delay_ms", delay},
                {"artifact_bytes", bytes}};
    }
    blueprint::Node call_node(int target) const {
        auto node = prototype;
        node.id = "child";
        node.manifest_node_id = "Builtin.Language";
        node.plugin_id = "openocean.language";
        node.language.kind = blueprint::LanguageNodeKind::kCall;
        node.language.target_asset_id = asset_id(target).value();
        return node;
    }
    project::BlueprintAsset callable(int id, const blueprint::Node& action) const {
        blueprint::Graph graph;
        graph.id = "acceptance-callable-" + std::to_string(id);
        blueprint::Node entry;
        entry.id = "entry";
        entry.manifest_node_id = "Builtin.Language";
        entry.language.kind = blueprint::LanguageNodeKind::kEntry;
        entry.control.kind = blueprint::ControlNodeKind::kEntry;
        entry.activation_mode = blueprint::NodeActivationMode::kExecAction;
        std::copy_if(prototype.inputs.begin(), prototype.inputs.end(),
                     std::back_inserter(entry.outputs),
                     [](const auto& pin) { return pin.kind == blueprint::PinKind::kData; });
        for (auto& pin : entry.outputs) pin.direction = blueprint::PinDirection::kOutput;
        blueprint::Pin entry_exec;
        entry_exec.id = "out";
        entry_exec.direction = blueprint::PinDirection::kOutput;
        entry_exec.kind = blueprint::PinKind::kExec;
        entry.outputs.push_back(std::move(entry_exec));
        blueprint::Node ret;
        ret.id = "return";
        ret.manifest_node_id = "Builtin.Language";
        ret.language.kind = blueprint::LanguageNodeKind::kReturn;
        ret.control.kind = blueprint::ControlNodeKind::kReturn;
        ret.activation_mode = blueprint::NodeActivationMode::kExecAction;
        std::copy_if(prototype.outputs.begin(), prototype.outputs.end(),
                     std::back_inserter(ret.inputs),
                     [](const auto& pin) { return pin.kind == blueprint::PinKind::kData; });
        for (auto& pin : ret.inputs) pin.direction = blueprint::PinDirection::kInput;
        blueprint::Pin return_exec;
        return_exec.id = "in";
        return_exec.direction = blueprint::PinDirection::kInput;
        return_exec.kind = blueprint::PinKind::kExec;
        ret.inputs.push_back(std::move(return_exec));
        const auto success = std::find_if(action.outputs.begin(), action.outputs.end(),
                                          [](const auto& pin) {
                                              return pin.kind == blueprint::PinKind::kExec &&
                                                     pin.exec.outcome_class ==
                                                         blueprint::ExecOutcomeClass::kSuccess;
                                          });
        check(success != action.outputs.end(), "procedure action success route missing");
        graph.execution_model = blueprint::GraphExecutionModel::kHybridToken;
        graph.nodes = {entry, action, ret};
        graph.edges = {link("request", "entry", "input", action.id, "input"),
                       link("response", action.id, "output", "return", "output"),
                       link("start", "entry", "out", action.id, "in"),
                       link("finish", action.id, success->id, "return", "in")};
        graph.edges[2].kind = blueprint::EdgeKind::kExec;
        graph.edges[3].kind = blueprint::EdgeKind::kExec;
        project::BlueprintAsset asset;
        asset.asset_id = asset_id(id);
        asset.asset_type = "function_blueprint";
        asset.display_name = graph.id;
        asset.document = require(blueprint::BlueprintDocument::from_graph(graph));
        asset.language.callable.kind = blueprint::CallableKind::kProcedure;
        asset.language.callable.signature_id = graph.id;
        for (const auto& pin : prototype.inputs) {
            if (pin.kind != blueprint::PinKind::kData) continue;
            asset.language.callable.parameters.push_back(
                {pin.id, blueprint::FunctionParameterDirection::kInput, pin.schema_id, pin.type_id,
                 true, std::nullopt});
        }
        for (const auto& pin : prototype.outputs) {
            if (pin.kind != blueprint::PinKind::kData) continue;
            asset.language.callable.parameters.push_back(
                {pin.id, blueprint::FunctionParameterDirection::kOutput, pin.schema_id, pin.type_id,
                 true, std::nullopt});
        }
        return asset;
    }
    void store(const project::BlueprintAsset& asset) {
        require(engine.create_blueprint_asset(
            project_id, asset, "Assets/Blueprints/" + asset.asset_id.value() + ".oobp.json",
            "acceptance"));
    }
    void configure(int i, const Json& value) {
        app::GraphPatch patch;
        app::GraphPatchOperation op;
        op.kind = app::GraphPatchKind::kSetNodePayloadJson;
        op.node_id = "call";
        op.payload = value;
        patch.operations.push_back(op);
        require(engine.apply_graph_patch(session(i), patch));
        auto document = require(blueprint::BlueprintDocument::from_json(
            require(engine.export_blueprint_document_json(session(i)))));
        check(document.node_payloads.contains("call") &&
                  document.node_payloads.at("call") == value,
              "project-bound session did not publish its committed payload");
    }
};
struct Observer {
    app::OpenOceanEngine& engine;
    Json samples = Json::array();
    std::size_t peak_runs = 0, peak_workers = 0, peak_bytes = 0;
    void sample() {
        const auto o = engine.resource_status().current.observation;
        peak_runs = std::max(peak_runs, o.active_runs);
        peak_workers = std::max(peak_workers, o.active_process_workers + o.idle_process_workers);
        peak_bytes = std::max(peak_bytes, o.shared_bytes);
        check(o.active_runs <= 4 && o.active_process_workers + o.idle_process_workers <= 8 &&
                  o.shared_bytes <= std::size_t{512} * 1024U * 1024U,
              "engine resource cap exceeded");
        const auto value = observation(o);
        if (samples.empty() || samples.back() != value) samples.push_back(value);
    }
    app::EngineRunStatus wait(const std::string& run) {
        const auto deadline = std::chrono::steady_clock::now() + 30s;
        while (std::chrono::steady_clock::now() < deadline) {
            sample();
            auto status = require(engine.run_status(run));
            if (status.status != api::RunnerStatus::kUnknown &&
                (status.lifecycle == app::SessionLifecycle::kCompleted ||
                 status.lifecycle == app::SessionLifecycle::kFailed ||
                 status.lifecycle == app::SessionLifecycle::kCancelled ||
                 status.lifecycle == app::SessionLifecycle::kPaused))
                return status;
            std::this_thread::sleep_for(2ms);
        }
        throw std::runtime_error("bounded run deadline exceeded: " + run);
    }
};
Json record(app::OpenOceanEngine& engine, const app::EngineRunStatus& status, const fs::path& root,
            int instance, std::size_t artifact_bytes) {
    auto events = require(engine.events_since(status.run_id, 0));
    check(events.dropped_count == 0, "event ring overflow");
    Json semantic_events = Json::array();
    int started = 0, terminal = 0;
    for (const auto& event : events.events) {
        check(event.run_id == status.run_id, "cross-run event contamination");
        if (event.type == "run_started") ++started;
        if (event.type == "run_completed" || event.type == "run_failed" ||
            event.type == "run_cancelled" || event.type == "run_paused")
            ++terminal;
        semantic_events.push_back({event.type, event.node_id, event.outcome_class});
    }
    check(
        started == 1 && terminal == 1,
        "top-level lifecycle must have exactly one start and terminal: " + semantic_events.dump());
    auto snapshot = require(provenance::ProvenanceWriter{}.read_json(status.snapshot_path));
    check(snapshot.metadata.run_id == status.run_id, "cross-run snapshot contamination");
    Json outputs = Json::array();
    for (const auto& output : snapshot.outputs)
        if (output.node_id == "call")
            outputs.push_back({output.pin_id, output.digest, output.size_bytes});
    if (status.ok())
        check(!outputs.empty(), "successful run missing committed root output");
    else if (status.lifecycle != app::SessionLifecycle::kPaused)
        check(outputs.empty(), "failed/cancelled run leaked committed root output");
    Json proof = Json::object();
    if (status.ok()) {
        auto original = status.run_id;
        if (original.ends_with("-resumed")) original.resize(original.size() - 8);
        std::ifstream input(root / "worker-evidence" / (original + ".json"));
        check(input.good(), "missing reference worker evidence");
        input >> proof;
        check(proof.at("run_id") == status.run_id || proof.at("run_id") == original,
              "cross-run worker invocation identity");
        check(proof.at("result") == 30 + instance,
              "reference arithmetic result belongs to another invocation");
        check(proof.at("artifact_bytes") == artifact_bytes, "reference artifact size mismatch");
        std::vector<std::uint8_t> expected(artifact_bytes,
                                           static_cast<std::uint8_t>(10 + instance));
        hashing::HashBuilder h;
        h.update(expected.data(), expected.size());
        check(proof.at("artifact_digest") == h.finalize().to_hex(),
              "reference artifact content belongs to another invocation");
        const auto source =
            std::find_if(snapshot.nodes.begin(), snapshot.nodes.end(), [&](const auto& node) {
                return node.node_id == proof.at("node_id").get<std::string>();
            });
        check(source != snapshot.nodes.end() && source->manifest_node_id == acceptance::node_id &&
                  source->attributes.at("language.asset_id") == asset_id(1).value(),
              "worker evidence does not match the nested snapshot source");
    }
    if (status.lifecycle == app::SessionLifecycle::kFailed) {
        std::ifstream fault(root / "worker-evidence" / (status.run_id + ".json.fault.json"));
        check(fault.good(), "failure happened before the intended post-Artifact injection");
        fault >> proof;
        check(proof.at("run_id") == status.run_id && proof.at("artifact_bytes") == artifact_bytes,
              "fault evidence belongs to another invocation");
        check(proof.at("mode") == "failure_after_artifact" ||
                  proof.at("mode") == "crash_after_artifact",
              "unexpected failure scenario");
    }
    return {{"worker_evidence", proof},
            {"run_id", status.run_id},
            {"lifecycle", std::string(app::to_string(status.lifecycle))},
            {"semantic_digest", digest(outputs)},
            {"event_digest", digest(semantic_events)},
            {"outputs", outputs},
            {"events", semantic_events},
            {"resource_final", observation(status.resources.current.observation)},
            {"resource_peak", observation(status.resources.peak)},
            {"snapshot", status.snapshot_path.string()}};
}
app::RunOptions options(const fs::path& root, const std::string& run, bool trace) {
    app::RunOptions o;
    o.run_id = run;
    o.snapshot_path = root / "snapshots" / (run + ".json");
    o.cache_root = root / "cache" / run;
    o.write_trace = trace;
    o.trace_path = root / "traces" / (run + ".ootrace");
    return o;
}
Json trace_benchmark(const fs::path& root, const std::string& mode, int repeats) {
    fs::create_directories(root / "snapshots");
    fs::create_directories(root / "traces");
    compiler::ExecutionPlan plan;
    plan.id = "trace-benchmark";
    plan.graph_id = "trace-benchmark";
    plan.version = 3;
    compiler::PlanNode call;
    call.node_id = "call";
    call.manifest_node_id = "Builtin.Language";
    call.plugin_id = "openocean.language";
    call.language.kind = blueprint::LanguageNodeKind::kCall;
    call.language.target_asset_id = "trace-leaf";
    compiler::PlanPinContract output;
    output.pin_id = "output";
    output.schema_id = "BuiltinValue";
    output.type_id = "builtin.value";
    call.outputs = {output};
    plan.nodes = {call};
    plan.topological_order = {"call"};
    plan.language.root_asset_id = "trace-root";
    plan.language.digest = "trace-benchmark-v1";
    compiler::CompiledCallable leaf;
    leaf.asset_id = "trace-leaf";
    leaf.asset_digest = "trace-leaf-v1";
    leaf.signature.kind = blueprint::CallableKind::kProcedure;
    leaf.signature.signature_id = "trace-outputs";
    leaf.signature.parameters = {{"output", blueprint::FunctionParameterDirection::kOutput,
                                  "BuiltinValue", "builtin.value", true, std::nullopt}};
    for (int i = 0; i < 64; ++i) {
        compiler::PlanNode node;
        node.node_id = "constant-" + std::to_string(i);
        node.manifest_node_id = "Builtin.Value.Number";
        node.plugin_id = "openocean.builtin";
        auto pin = output;
        pin.pin_id = "value";
        node.outputs = {pin};
        leaf.nodes.push_back(node);
        leaf.topological_order.push_back(node.node_id);
        leaf.node_payloads[node.node_id] = {{"value", i}};
    }
    compiler::PlanNode ret;
    ret.node_id = "return";
    ret.manifest_node_id = "Builtin.Language";
    ret.language.kind = blueprint::LanguageNodeKind::kReturn;
    ret.inputs = {output};
    leaf.nodes.push_back(ret);
    leaf.topological_order.push_back(ret.node_id);
    compiler::PlanEdge edge;
    edge.edge_id = "return-value";
    edge.from_node_id = "constant-63";
    edge.from_pin_id = "value";
    edge.to_node_id = "return";
    edge.to_pin_id = "output";
    edge.schema_id = "BuiltinValue";
    edge.from_type_id = "builtin.value";
    edge.to_type_id = "builtin.value";
    edge.connection.resolution = compiler::PlanConnectionResolution::kDirectBinding;
    edge.connection.upstream_schema_id = "BuiltinValue";
    edge.connection.downstream_schema_id = "BuiltinValue";
    leaf.edges = {edge};
    plan.language.callables = {leaf};
    runtime::NodeExecutorRegistry registry;
    require(nodes::install_builtin_node_executors(registry));
    concurrency::ThreadPool threads(concurrency::ThreadPoolOptions{.num_workers = 4});
    api::Runner runner;
    Json samples = Json::array();
    std::string expected;
    for (int i = -2; i < repeats; ++i) {
        api::RunnerRequest request;
        request.precompiled_plan = plan;
        request.run_id = "trace-" + std::to_string(i + 2);
        request.workflow_name = "Nested constant workload";
        request.node_executors = &registry;
        request.thread_pool = &threads;
        request.cache_root = root / "cache" / request.run_id;
        request.snapshot_path = root / "snapshots" / (request.run_id + ".json");
        if (mode != "trace-baseline") {
            trace::TraceSessionConfig config;
            config.enabled = mode == "trace-standard";
            config.output_path = root / "traces" / (request.run_id + ".ootrace");
            request.trace_config = config;
        }
        const auto started = std::chrono::steady_clock::now();
        auto result = runner.run(request);
        const auto elapsed = std::chrono::duration_cast<std::chrono::nanoseconds>(
                                 std::chrono::steady_clock::now() - started)
                                 .count();
        if (!result.ok()) {
            std::string message = "trace workload failed";
            for (const auto& d : result.diagnostics) message += "; " + d.message;
            throw std::runtime_error(message);
        }
        auto snapshot = require(provenance::ProvenanceWriter{}.read_json(request.snapshot_path));
        Json outputs = Json::array();
        for (const auto& value : snapshot.outputs)
            if (value.node_id == "call")
                outputs.push_back({value.pin_id, value.digest, value.size_bytes});
        check(!outputs.empty(), "trace benchmark missing public output");
        auto value = digest(outputs);
        if (expected.empty()) expected = value;
        check(value == expected, "trace workload semantic mismatch");
        if (i >= 0) samples.push_back(elapsed);
    }
    return {{"format", "openocean.framework_acceptance.trace.v1"},
            {"compiled_commit", OO_GIT_COMMIT},
            {"build_configuration", OO_BUILD_CONFIGURATION},
            {"certified", false},
            {"passed", true},
            {"mode", mode},
            {"workload", "64 nested frozen constants and typed return"},
            {"semantic_digest", expected},
            {"samples_ns", samples},
            {"warmup_runs", 2}};
}

}  // namespace
int run_acceptance(int argc, char** argv) {
    Json report = {{"format", "openocean.framework_acceptance.batch.v1"},
                   {"certified", false},
                   {"compiled_commit", OO_GIT_COMMIT},
                   {"build_configuration", OO_BUILD_CONFIGURATION},
                   {"runs", Json::array()}};
    fs::path root, output, worker;
    std::string scenario = "mixed";
    int repeats = 1;
    std::size_t bytes = std::size_t{4} * 1024U * 1024U;
    bool trace = false;
    std::uint64_t duration_ms = 0;
    try {
        for (int i = 1; i < argc; ++i) {
            std::string arg = argv[i];
            check(i + 1 < argc, "argument needs value");
            std::string value = argv[++i];
            if (arg == "--root")
                root = value;
            else if (arg == "--output")
                output = value;
            else if (arg == "--worker")
                worker = fs::absolute(value);
            else if (arg == "--scenario")
                scenario = value;
            else if (arg == "--repeats")
                repeats = decimal_argument<int>(value);
            else if (arg == "--artifact-bytes")
                bytes = decimal_argument<unsigned long long>(value);
            else if (arg == "--trace")
                trace = value == "standard";
            else if (arg == "--duration-ms")
                duration_ms = decimal_argument<unsigned long long>(value);
            else
                throw std::runtime_error("unknown argument: " + arg);
        }
        check(scenario == "determinism" || scenario == "mixed" || scenario == "pressure" ||
                  scenario == "soak" || scenario == "trace-baseline" || scenario == "trace-off" ||
                  scenario == "trace-standard",
              "unknown scenario");
        check(duration_ms == 0 || scenario == "soak", "duration applies only to soak");
        check(!fs::exists(output), "evidence output must be new");
        check(
            !root.empty() && !output.empty() && !worker.empty() && repeats > 0 && repeats <= 10000,
            "required: --root --output --worker; bounded repeats");
        check(!fs::exists(root), "run root must be new");
        fs::create_directories(root);
        if (scenario.starts_with("trace-")) {
            report = trace_benchmark(root, scenario, repeats);
        } else {
            app::EngineConfig config;
            config.workspace_root = root / "workspace";
            config.plugin_store_root = root / "plugins";
            config.cache_root = root / "cache";
            config.snapshot_root = root / "snapshots";
            config.report_root = root / "reports";
            config.trace_root = root / "traces";
            config.process_pool_root = root / "processes";
            config.thread_pool_workers = 4;
            config.thread_pool_io_workers = 8;
            config.event_ring_capacity = 8192;
            config.max_concurrent_runs = 4;
            config.process_max_workers = 8;
            app::OpenOceanEngine engine(config);
            Workload workload(engine, root, worker);
            Observer observer{engine};
            report["dependency_lock"] = workload.locks;
            if (!output.parent_path().empty()) fs::create_directories(output.parent_path());
            std::ofstream journal(output.string() + ".runs.jsonl");
            std::uint64_t run_count = 0;
            auto append = [&](Json row) {
                journal << row.dump() << '\n';
                journal.flush();
                check(journal.good(), "per-run evidence journal could not be persisted");
                ++run_count;
                if (scenario != "soak") report["runs"].push_back(std::move(row));
            };
            if (scenario == "determinism") {
                std::string expected;
                for (int iteration = 0; iteration < repeats; ++iteration) {
                    const auto run = "deterministic-" + std::to_string(iteration);
                    auto payload = Workload::payload("success", 0, 0, bytes);
                    payload["evidence_path"] =
                        (root / "worker-evidence" / (run + ".json")).string();
                    workload.configure(0, payload);
                    const auto begin = std::chrono::steady_clock::now();
                    auto status = require(
                        engine.run_blocking(Workload::session(0), options(root, run, trace)));
                    if (!status.ok()) {
                        std::string message = "deterministic run failed";
                        for (const auto& d : status.diagnostics) message += "; " + d.message;
                        throw std::runtime_error(message);
                    }
                    auto row = record(engine, status, root, 0, bytes);
                    row["elapsed_ns"] = std::chrono::duration_cast<std::chrono::nanoseconds>(
                                            std::chrono::steady_clock::now() - begin)
                                            .count();
                    const auto actual = row.at("semantic_digest").get<std::string>() +
                                        row.at("event_digest").get<std::string>();
                    if (expected.empty())
                        expected = actual;
                    else
                        check(actual == expected, "deterministic semantic/event sequence mismatch");
                    append(row);
                    observer.sample();
                }
            } else if (scenario == "mixed" || scenario == "pressure" || scenario == "soak") {
                check(scenario != "soak" || (duration_ms > 0 && duration_ms <= 28800000),
                      "soak must have bounded duration up to eight hours");
                const auto soak_started = std::chrono::steady_clock::now();
                std::size_t completed_batches = 0;
                for (int iteration = 0;
                     iteration < (scenario == "soak" ? std::max(repeats, 2) : repeats) ||
                     (scenario == "soak" && std::chrono::steady_clock::now() - soak_started <
                                                std::chrono::milliseconds(duration_ms));
                     ++iteration) {
                    const std::string batch_scenario =
                        scenario == "soak" ? (iteration % 2 == 0 ? "mixed" : "pressure") : scenario;
                    std::array<std::string, 4> runs;
                    for (int i = 0; i < 4; ++i) {
                        runs[static_cast<std::size_t>(i)] =
                            "batch-" + std::to_string(iteration) + "-" + std::to_string(i);
                        auto payload = Workload::payload(
                            batch_scenario == "mixed" && i == 1
                                ? (iteration % 4 == 0 ? "failure_after_artifact"
                                                      : "crash_after_artifact")
                                : "success",
                            i, batch_scenario == "mixed" && i == 0 ? 2000 : 200, bytes);
                        payload["evidence_path"] = (root / "worker-evidence" /
                                                    (runs[static_cast<std::size_t>(i)] + ".json"))
                                                       .string();
                        workload.configure(i, payload);
                        debug::DebugSessionConfig debug;
                        debug.debug_session_id = "debug-" + runs[static_cast<std::size_t>(i)];
                        debug::DebugBreakpoint point;
                        point.breakpoint_id = "nested-hold";
                        point.kind = debug::DebugBreakpointKind::kBeforeNode;
                        point.node_id = "worker";
                        debug.breakpoints = {point};
                        require(engine.start_debug_run(
                            Workload::session(i), debug,
                            options(root, runs[static_cast<std::size_t>(i)], trace)));
                    }
                    const auto deadline = std::chrono::steady_clock::now() + 15s;
                    for (;;) {
                        bool all = true;
                        for (const auto& run : runs)
                            all = all && require(engine.debug_status("debug-" + run)).state ==
                                             debug::DebugSessionState::kPaused;
                        observer.sample();
                        if (all) break;
                        if (std::chrono::steady_clock::now() >= deadline) {
                            std::string states = "four nested runs did not overlap:";
                            for (const auto& run : runs) {
                                const auto state = require(engine.debug_status("debug-" + run));
                                states += " " + run + "=" +
                                          std::to_string(static_cast<int>(state.state));
                            }
                            throw std::runtime_error(states);
                        }
                        std::this_thread::sleep_for(2ms);
                    }
                    auto fifth = engine.start_run(
                        Workload::session(4),
                        options(root, "rejected-" + std::to_string(iteration), false));
                    check(!fifth.ok() && fifth.status().code() == ErrorCode::kResourceExhausted,
                          "fifth active run was not rejected");
                    if (batch_scenario == "mixed") {
                        require(engine.request_pause(runs[2], "nested checkpoint acceptance"));
                    }
                    for (int i = 0; i < 4; ++i)
                        require(
                            engine.debug_continue("debug-" + runs[static_cast<std::size_t>(i)]));
                    if (batch_scenario == "mixed") {
                        const auto started_path =
                            root / "worker-evidence" / (runs[0] + ".json.started.json");
                        const auto cancellation_deadline = std::chrono::steady_clock::now() + 15s;
                        while (!fs::is_regular_file(started_path)) {
                            observer.sample();
                            check(std::chrono::steady_clock::now() < cancellation_deadline,
                                  "cancellation worker did not start");
                            std::this_thread::sleep_for(2ms);
                        }
                        require(engine.request_cancel(runs[0]));
                    }
                    for (int i = 0; i < 4; ++i) {
                        auto status = observer.wait(runs[static_cast<std::size_t>(i)]);
                        const auto expected = batch_scenario == "pressure"
                                                  ? app::SessionLifecycle::kCompleted
                                              : i == 0 ? app::SessionLifecycle::kCancelled
                                              : i == 1 ? app::SessionLifecycle::kFailed
                                              : i == 2 ? app::SessionLifecycle::kPaused
                                                       : app::SessionLifecycle::kCompleted;
                        if (status.lifecycle != expected) {
                            std::string message = "mixed terminal status mismatch: " +
                                                  runs[static_cast<std::size_t>(i)];
                            for (const auto& d : status.diagnostics) message += "; " + d.message;
                            throw std::runtime_error(message);
                        }
                        append(record(engine, status, root, i, bytes));
                        if (batch_scenario == "mixed" && i == 2) {
                            auto resume = options(
                                root, runs[static_cast<std::size_t>(i)] + "-resumed", trace);
                            resume.resume_snapshot_path = status.snapshot_path;
                            require(engine.resume_run(Workload::session(i), resume));
                            auto resumed = observer.wait(resume.run_id);
                            check(resumed.ok(), "nested persisted resume failed");
                            append(record(engine, resumed, root, i, bytes));
                        }
                    }
                    ++completed_batches;
                }
                report["elapsed_ms"] = std::chrono::duration_cast<std::chrono::milliseconds>(
                                           std::chrono::steady_clock::now() - soak_started)
                                           .count();
                report["completed_batches"] = completed_batches;
                if (scenario == "pressure" || scenario == "soak") {
                    check(observer.peak_workers >= 2, "concurrent real workers were not observed");
                    if (bytes)
                        check(observer.peak_bytes >= 2 * bytes,
                              "overlapping shared Artifact allocations were not observed");
                }
                check(observer.peak_runs == 4,
                      "four real overlapping engine runs were not observed");
            } else
                throw std::runtime_error("unknown scenario");
            const auto drain_deadline = std::chrono::steady_clock::now() + 10s;
            while (!engine.resource_status().current.observation.quiescent() &&
                   std::chrono::steady_clock::now() < drain_deadline) {
                observer.sample();
                std::this_thread::sleep_for(5ms);
            }
            report["drained"] = engine.resource_status().current.observation.quiescent();
            check(report["drained"].get<bool>(), "engine managed resources did not drain");
            report["run_count"] = run_count;
            report["run_journal"] = output.string() + ".runs.jsonl";
            observer.sample();
            report["resource_samples"] = observer.samples;
            report["peak"] = {{"runs", observer.peak_runs},
                              {"workers", observer.peak_workers},
                              {"shared_bytes", observer.peak_bytes}};
            report["passed"] = true;
        }
    } catch (const std::exception& error) {
        report["passed"] = false;
        report["error"] = error.what();
        std::cerr << error.what() << '\n';
    }
    if (!output.empty() && !fs::exists(output)) {
        if (!output.parent_path().empty()) fs::create_directories(output.parent_path());
        std::ofstream file(output);
        file << report.dump(2) << '\n';
    }
    return report.value("passed", false) ? 0 : 1;
}

int main(int argc, char** argv) {
    try {
        return run_acceptance(argc, argv);
    } catch (const std::exception& error) {
        return std::fprintf(stderr, "%s\n", error.what()) < 0 ? 2 : 1;
    } catch (...) {
        return std::fputs("unhandled acceptance runner failure\n", stderr) == EOF ? 2 : 1;
    }
}
