#include "openocean/app/openocean_engine.hpp"
#include "openocean/plugin/sdk.hpp"
#include "openocean/provenance/provenance_writer.hpp"

#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <system_error>
#include <utility>

using namespace openocean;

namespace {

struct TempRoot {
    TempRoot() {
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        path = std::filesystem::temp_directory_path() /
               ("openocean_engine_test_" + std::to_string(stamp));
        std::filesystem::create_directories(path);
    }

    ~TempRoot() {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
    }

    std::filesystem::path path;
};

std::string read_text(const std::filesystem::path& path) {
    std::ifstream file(path, std::ios::binary);
    REQUIRE(file.is_open());
    std::ostringstream buffer;
    buffer << file.rdbuf();
    return buffer.str();
}

void write_text(const std::filesystem::path& path, const std::string& text) {
    std::filesystem::create_directories(path.parent_path());
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    REQUIRE(file.is_open());
    file << text;
}

app::EngineConfig engine_config(const TempRoot& temp) {
    app::EngineConfig config;
    config.workspace_root = temp.path / "workspace";
    config.plugin_store_root = temp.path / "plugin_store";
    config.cache_root = temp.path / "cache";
    config.snapshot_root = temp.path / "snapshots";
    config.report_root = temp.path / "reports";
    config.process_pool_root = temp.path / "process_pool";
    config.max_concurrent_runs = 1;
    config.event_ring_capacity = 4;
    return config;
}

blueprint::Pin pin(std::string id,
                   blueprint::PinDirection direction,
                   std::string schema_id) {
    blueprint::Pin out;
    out.id = std::move(id);
    out.display_name = out.id;
    out.direction = direction;
    out.kind = blueprint::PinKind::kData;
    out.schema_id = std::move(schema_id);
    out.type_id = out.schema_id + ".payload";
    return out;
}

blueprint::Node minimal_node(std::string id) {
    blueprint::Node node;
    node.id = std::move(id);
    node.manifest_node_id = "Example.Node";
    node.display_name = "Example Node";
    node.plugin_id = "example.plugin";
    node.plugin_version = "1.0.0";
    node.abi_version = "test.abi";
    node.inputs.push_back(pin("input", blueprint::PinDirection::kInput, "example.input.v1"));
    node.outputs.push_back(pin("output", blueprint::PinDirection::kOutput, "example.output.v1"));
    return node;
}

blueprint::Node builtin_value_number_node(std::string id) {
    blueprint::Node node;
    node.id = std::move(id);
    node.manifest_node_id = "Builtin.Value.Number";
    node.display_name = "Number";
    node.plugin_id = "openocean.builtin";
    node.plugin_version = "0.7.0";
    node.abi_version = "m07";
    node.outputs.push_back(pin("value", blueprint::PinDirection::kOutput, "BuiltinValue"));
    node.outputs.back().type_id = "builtin.value";
    return node;
}

blueprint::Node builtin_save_json_node(std::string id) {
    blueprint::Node node;
    node.id = std::move(id);
    node.manifest_node_id = "Builtin.Sink.SaveJson";
    node.display_name = "Save JSON";
    node.plugin_id = "openocean.builtin";
    node.plugin_version = "0.7.0";
    node.abi_version = "m07";
    node.inputs.push_back(pin("data", blueprint::PinDirection::kInput, "BuiltinValue"));
    node.inputs.back().type_id = "builtin.value";
    node.outputs.push_back(pin("summary", blueprint::PinDirection::kOutput, "BuiltinSinkSummary"));
    node.outputs.back().type_id = "builtin.sink_summary";
    return node;
}

blueprint::Graph minimal_graph() {
    blueprint::Graph graph;
    graph.id = "engine.graph";
    graph.metadata.name = "Engine Graph";
    const bool added = graph.add_node(minimal_node("node_a"));
    REQUIRE(added);
    return graph;
}

blueprint::Graph builtin_control_sink_graph() {
    blueprint::Graph graph;
    graph.id = "engine.builtin.socket.graph";
    graph.metadata.name = "Engine Builtin Socket Graph";
    REQUIRE(graph.add_node(builtin_value_number_node("freq_control")));
    REQUIRE(graph.add_node(builtin_save_json_node("save_json")));

    blueprint::Edge edge;
    edge.id = "edge_control_to_sink";
    edge.from_node_id = "freq_control";
    edge.from_pin_id = "value";
    edge.to_node_id = "save_json";
    edge.to_pin_id = "data";
    REQUIRE(graph.add_edge(std::move(edge)));
    return graph;
}

void install_mock_bellhop_package(app::OpenOceanEngine& engine,
                                  const std::filesystem::path& apkg_path) {
    const std::filesystem::path worker = OO_PROCESS_POOL_MOCK_WORKER_PATH;
    REQUIRE(std::filesystem::is_regular_file(worker));

    auto package = plugin::build_bellhop2d_process_worker_package(worker.string());
    REQUIRE(package.ok());
    auto built = plugin::build_apkg_package(package, apkg_path);
    REQUIRE(built.ok());
    auto installed = engine.install_plugin(apkg_path);
    REQUIRE(installed.ok());
}

}  // namespace

TEST_CASE("OpenOceanEngine manages sessions and graph patches",
          "[unit][app][facade]") {
    TempRoot temp;
    app::OpenOceanEngine engine(engine_config(temp));

    auto created = engine.create_session("ui.session");
    REQUIRE(created.ok());
    REQUIRE(created.value().lifecycle == app::SessionLifecycle::kIdle);
    REQUIRE(engine.create_session("ui.session").is_error());
    REQUIRE(engine.create_session("bad id with spaces").is_error());

    REQUIRE(engine.set_graph_json("ui.session", minimal_graph().to_json()).ok());
    auto exported = engine.export_graph_json("ui.session");
    REQUIRE(exported.ok());
    auto exported_json = nlohmann::json::parse(exported.value());
    REQUIRE(exported_json.at("id") == "engine.graph");

    app::GraphPatch patch;
    app::GraphPatchOperation add_node;
    add_node.kind = app::GraphPatchKind::kAddNode;
    add_node.node = minimal_node("node_b");
    patch.operations.push_back(std::move(add_node));

    app::GraphPatchOperation add_edge;
    add_edge.kind = app::GraphPatchKind::kAddEdge;
    add_edge.edge.id = "edge_ab";
    add_edge.edge.from_node_id = "node_a";
    add_edge.edge.from_pin_id = "output";
    add_edge.edge.to_node_id = "node_b";
    add_edge.edge.to_pin_id = "input";
    patch.operations.push_back(std::move(add_edge));

    app::GraphPatchOperation payload;
    payload.kind = app::GraphPatchKind::kSetNodePayloadJson;
    payload.node_id = "node_a";
    payload.payload_json = R"({"lhs":1,"rhs":1})";
    patch.operations.push_back(std::move(payload));

    REQUIRE(engine.apply_graph_patch("ui.session", patch).ok());
    auto sessions = engine.list_sessions();
    REQUIRE(sessions.size() == 1);
    REQUIRE(sessions.front().graph_revision == 2);

    app::GraphPatch bad_payload;
    app::GraphPatchOperation bad;
    bad.kind = app::GraphPatchKind::kSetNodePayloadJson;
    bad.node_id = "node_a";
    bad.payload_json = "{not-json";
    bad_payload.operations.push_back(std::move(bad));
    REQUIRE(engine.apply_graph_patch("ui.session", bad_payload).is_error());

    REQUIRE(engine.close_session("ui.session").ok());
    REQUIRE(engine.close_session("ui.session").is_error());
}

TEST_CASE("OpenOceanEngine installs plugins, resolves runtime, and runs through Runner",
          "[unit][app][facade][plugin][runtime_host][oob]") {
    TempRoot temp;
    app::OpenOceanEngine engine(engine_config(temp));
    install_mock_bellhop_package(engine, temp.path / "bellhop.apkg");

    auto plugins = engine.list_plugins();
    REQUIRE(plugins.ok());
    REQUIRE(plugins.value().size() == 1);
    REQUIRE(plugins.value().front().plugin_id == "openocean.acoustic.bellhop2d");

    auto resolved = engine.resolve_plugin_runtime("openocean.acoustic.bellhop2d");
    REQUIRE(resolved.ok());
    REQUIRE(resolved.value().spec.pool_key.plugin_id == "openocean.acoustic.bellhop2d");
    REQUIRE(resolved.value().spec.pool_key.protocol_version == "openocean.process_worker.v2");

    auto graph = plugin::load_installed_sample_graph(temp.path / "plugin_store",
                                                     "openocean.acoustic.bellhop2d");
    REQUIRE(graph.ok());
    auto payload = plugin::load_installed_sample_payload(temp.path / "plugin_store",
                                                        "openocean.acoustic.bellhop2d");
    REQUIRE(payload.ok());

    auto session = engine.create_session("bellhop.session", std::move(graph).value());
    REQUIRE(session.ok());

    app::GraphPatch patch;
    app::GraphPatchOperation payload_patch;
    payload_patch.kind = app::GraphPatchKind::kSetNodePayloadJson;
    payload_patch.node_id = "sample_node";
    payload_patch.payload_json = std::string(payload.value().begin(), payload.value().end());
    patch.operations.push_back(std::move(payload_patch));
    REQUIRE(engine.apply_graph_patch("bellhop.session", patch).ok());

    app::RunOptions options;
    options.run_id = "facade-oob-run";
    options.workflow_name = "Facade OOB Bellhop smoke";
    options.snapshot_path = temp.path / "facade_snapshot.json";
    options.report_path = temp.path / "facade_report.html";
    options.write_report = true;

    auto status = engine.run_blocking("bellhop.session", options);
    REQUIRE(status.ok());
    REQUIRE(status.value().ok());
    REQUIRE(std::filesystem::is_regular_file(options.snapshot_path));
    REQUIRE(std::filesystem::is_regular_file(options.report_path));

    auto events = engine.events_since("facade-oob-run", 0);
    REQUIRE(events.ok());
    REQUIRE_FALSE(events.value().events.empty());

    provenance::ProvenanceWriter writer;
    auto snapshot = writer.read_json(options.snapshot_path);
    REQUIRE(snapshot.ok());
    REQUIRE(snapshot.value().metadata.run_id == "facade-oob-run");
    REQUIRE(snapshot.value().nodes.size() == 1);
    REQUIRE(snapshot.value().nodes.front().node_id == "sample_node");
    REQUIRE(snapshot.value().nodes.front().completed);
    REQUIRE_FALSE(snapshot.value().nodes.front().failed);
    REQUIRE(snapshot.value().nodes.front().plugin_id == "openocean.acoustic.bellhop2d");
    const auto attrs = snapshot.value().nodes.front().attributes;
    REQUIRE(attrs.at("process.worker.plugin_id") == "openocean.acoustic.bellhop2d");
    REQUIRE(attrs.at("process.worker.protocol") == "openocean.process_worker.v2");
    REQUIRE(attrs.at("stable_abi.schema_id") == "openocean.bellhop2d.run_request.v1");
    REQUIRE(read_text(options.report_path).find("openocean.acoustic.bellhop2d") !=
            std::string::npos);
}

TEST_CASE("OpenOceanEngine runs builtin value control to sink through Runner",
          "[unit][app][facade][builtin][socket]") {
    TempRoot temp;
    app::OpenOceanEngine engine(engine_config(temp));

    auto session = engine.create_session("builtin.socket.session", builtin_control_sink_graph());
    REQUIRE(session.ok());

    app::GraphPatch patch;
    app::GraphPatchOperation value_payload;
    value_payload.kind = app::GraphPatchKind::kSetNodePayloadJson;
    value_payload.node_id = "freq_control";
    value_payload.payload_json = R"({"value":75.5})";
    patch.operations.push_back(std::move(value_payload));

    app::GraphPatchOperation sink_payload;
    sink_payload.kind = app::GraphPatchKind::kSetNodePayloadJson;
    sink_payload.node_id = "save_json";
    sink_payload.payload_json = R"({"path":"socket_value.json"})";
    patch.operations.push_back(std::move(sink_payload));
    REQUIRE(engine.apply_graph_patch("builtin.socket.session", patch).ok());

    app::RunOptions options;
    options.run_id = "builtin-socket-run";
    options.workflow_name = "Builtin control to sink";
    options.snapshot_path = temp.path / "builtin_socket_snapshot.json";
    options.report_path = temp.path / "builtin_socket_report.html";
    options.write_report = true;

    auto status = engine.run_blocking("builtin.socket.session", options);
    REQUIRE(status.ok());
    REQUIRE(status.value().ok());
    REQUIRE(std::filesystem::is_regular_file(options.snapshot_path));
    REQUIRE(std::filesystem::is_regular_file(options.report_path));

    const auto saved_path = temp.path / "workspace" / "artifacts" /
                           "builtin-socket-run" / "socket_value.json";
    REQUIRE(std::filesystem::is_regular_file(saved_path));
    REQUIRE(nlohmann::json::parse(read_text(saved_path)).at("value") == 75.5);

    provenance::ProvenanceWriter writer;
    auto snapshot = writer.read_json(options.snapshot_path);
    REQUIRE(snapshot.ok());
    REQUIRE(snapshot.value().nodes.size() == 2);
    REQUIRE(read_text(options.report_path).find("Builtin.Sink.SaveJson") != std::string::npos);
}

TEST_CASE("OpenOceanEngine reports defensive errors for missing runtime state",
          "[unit][app][facade][defensive]") {
    TempRoot temp;
    app::OpenOceanEngine engine(engine_config(temp));

    REQUIRE(engine.export_graph_json("missing").is_error());
    REQUIRE(engine.apply_graph_patch("missing", app::GraphPatch{}).is_error());
    REQUIRE_FALSE(engine.validate_graph("missing").ok());
    REQUIRE(engine.run_blocking("missing").is_error());
    REQUIRE(engine.request_pause("missing-run", "pause").is_error());
    REQUIRE(engine.request_cancel("missing-run").is_error());
    REQUIRE(engine.run_status("missing-run").is_error());
    REQUIRE(engine.events_since("missing-run", 0).is_error());
}

TEST_CASE("OpenOceanEngine graph editing API covers defensive patch matrix",
          "[unit][app][facade][defensive]") {
    TempRoot temp;
    app::OpenOceanEngine engine(engine_config(temp));
    REQUIRE(engine.create_session("patch.session", minimal_graph()).ok());

    REQUIRE(engine.set_graph_json("missing", minimal_graph().to_json()).is_error());
    REQUIRE(engine.set_graph_json("patch.session", "[]").is_error());
    REQUIRE(engine.set_graph_json("patch.session",
                                  R"({"graph_id":"fallback.graph","nodes":[],"edges":[]})")
                .ok());
    auto fallback = engine.export_graph_json("patch.session");
    REQUIRE(fallback.ok());
    REQUIRE(nlohmann::json::parse(fallback.value()).at("id") == "fallback.graph");
    REQUIRE(engine.set_graph_json("patch.session", minimal_graph().to_json()).ok());

    auto apply_one = [&](app::GraphPatchOperation op) {
        app::GraphPatch patch;
        patch.operations.push_back(std::move(op));
        return engine.apply_graph_patch("patch.session", patch);
    };

    app::GraphPatchOperation duplicate_node;
    duplicate_node.kind = app::GraphPatchKind::kAddNode;
    duplicate_node.node = minimal_node("node_a");
    REQUIRE(apply_one(std::move(duplicate_node)).is_error());

    app::GraphPatchOperation update_missing;
    update_missing.kind = app::GraphPatchKind::kUpdateNode;
    update_missing.node = minimal_node("missing_node");
    REQUIRE(apply_one(std::move(update_missing)).is_error());

    app::GraphPatchOperation update_existing;
    update_existing.kind = app::GraphPatchKind::kUpdateNode;
    update_existing.node = minimal_node("node_a");
    update_existing.node.display_name = "Updated";
    REQUIRE(apply_one(std::move(update_existing)).ok());

    app::GraphPatchOperation remove_missing_node;
    remove_missing_node.kind = app::GraphPatchKind::kRemoveNode;
    remove_missing_node.node_id = "missing_node";
    REQUIRE(apply_one(std::move(remove_missing_node)).is_error());

    app::GraphPatchOperation bad_edge;
    bad_edge.kind = app::GraphPatchKind::kAddEdge;
    REQUIRE(apply_one(std::move(bad_edge)).is_error());

    app::GraphPatchOperation add_node_b;
    add_node_b.kind = app::GraphPatchKind::kAddNode;
    add_node_b.node = minimal_node("node_b");
    REQUIRE(apply_one(std::move(add_node_b)).ok());

    app::GraphPatchOperation add_edge;
    add_edge.kind = app::GraphPatchKind::kAddEdge;
    add_edge.edge.id = "edge_ab";
    add_edge.edge.from_node_id = "node_a";
    add_edge.edge.from_pin_id = "output";
    add_edge.edge.to_node_id = "node_b";
    add_edge.edge.to_pin_id = "input";
    REQUIRE(apply_one(std::move(add_edge)).ok());

    app::GraphPatchOperation remove_missing_edge;
    remove_missing_edge.kind = app::GraphPatchKind::kRemoveEdge;
    remove_missing_edge.edge_id = "missing_edge";
    REQUIRE(apply_one(std::move(remove_missing_edge)).is_error());

    app::GraphPatchOperation payload_missing;
    payload_missing.kind = app::GraphPatchKind::kSetNodePayloadJson;
    payload_missing.node_id = "missing_node";
    payload_missing.payload_json = R"({"ok":true})";
    REQUIRE(apply_one(std::move(payload_missing)).is_error());

    app::GraphPatchOperation bindings_missing;
    bindings_missing.kind = app::GraphPatchKind::kSetEdgeFieldBindings;
    bindings_missing.edge_id = "missing_edge";
    REQUIRE(apply_one(std::move(bindings_missing)).is_error());

    app::GraphPatchOperation bindings;
    bindings.kind = app::GraphPatchKind::kSetEdgeFieldBindings;
    bindings.edge_id = "edge_ab";
    contracts::FieldBinding binding;
    binding.target_field = "rhs";
    binding.source = contracts::BindingSource::fixed_value("1");
    bindings.field_bindings.push_back(binding);
    REQUIRE(apply_one(std::move(bindings)).ok());

    app::GraphPatchOperation metadata;
    metadata.kind = app::GraphPatchKind::kSetGraphMetadata;
    metadata.metadata.name = "Patched Graph";
    REQUIRE(apply_one(std::move(metadata)).ok());

    app::GraphPatchOperation remove_edge;
    remove_edge.kind = app::GraphPatchKind::kRemoveEdge;
    remove_edge.edge_id = "edge_ab";
    REQUIRE(apply_one(std::move(remove_edge)).ok());

    app::GraphPatchOperation remove_node;
    remove_node.kind = app::GraphPatchKind::kRemoveNode;
    remove_node.node_id = "node_b";
    REQUIRE(apply_one(std::move(remove_node)).ok());
}

TEST_CASE("OpenOceanEngine run and report requests fail safely at facade boundary",
          "[unit][app][facade][defensive]") {
    TempRoot temp;
    app::OpenOceanEngine engine(engine_config(temp));
    REQUIRE(engine.create_session("run.session", minimal_graph()).ok());

    app::RunOptions bad_run_id;
    bad_run_id.run_id = "bad id";
    REQUIRE(engine.run_blocking("run.session", bad_run_id).is_error());

    REQUIRE(engine.build_report({}, temp.path / "report.html").is_error());
    REQUIRE(engine.build_report(temp.path / "missing_snapshot.json",
                                temp.path / "report.html").is_error());

    app::EngineConfig bad_config = engine_config(temp);
    bad_config.cache_root = temp.path / "cache_as_file";
    write_text(bad_config.cache_root, "not a directory");
    app::OpenOceanEngine bad_engine(bad_config);
    REQUIRE(bad_engine.create_session("dir.session", minimal_graph()).ok());

    app::RunOptions options;
    options.run_id = "dir-failure";
    options.snapshot_path = temp.path / "dir_failure_snapshot.json";
    auto status = bad_engine.run_blocking("dir.session", options);
    REQUIRE(status.ok());
    REQUIRE(status.value().lifecycle == app::SessionLifecycle::kFailed);
    REQUIRE(status.value().status == api::RunnerStatus::kInvalidRequest);
    REQUIRE_FALSE(status.value().diagnostics.empty());
}
