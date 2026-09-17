#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <future>
#include <mutex>
#include <nlohmann/json.hpp>
#include <sstream>
#include <string>
#include <system_error>
#include <thread>
#include <utility>

#include "../../../src/app/engine/execution.hpp"
#include "../../../src/app/engine/preparation.hpp"
#include "../../../src/app/engine/projects.hpp"
#include "../../../src/app/engine/sessions.hpp"
#include "openocean/app/openocean_engine.hpp"
#include "openocean/plugin/sdk.hpp"
#include "openocean/provenance/provenance_writer.hpp"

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
    config.trace_root = temp.path / "traces";
    config.process_pool_root = temp.path / "process_pool";
    config.max_concurrent_runs = 1;
    config.event_ring_capacity = 4;
    return config;
}

blueprint::Pin pin(std::string id, blueprint::PinDirection direction, std::string schema_id) {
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
    node.inputs.push_back(pin("input", blueprint::PinDirection::kInput, "BuiltinValue"));
    node.outputs.push_back(pin("output", blueprint::PinDirection::kOutput, "BuiltinValue"));
    node.inputs.back().type_id = "builtin.value";
    node.outputs.back().type_id = "builtin.value";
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

void install_mock_process_package(app::OpenOceanEngine& engine,
                                  const std::filesystem::path& apkg_path) {
    const std::filesystem::path worker = OO_PROCESS_POOL_MOCK_WORKER_PATH;
    REQUIRE(std::filesystem::is_regular_file(worker));

    auto package = plugin::build_core_chain_process_worker_package(worker.string());
    REQUIRE(package.ok());
    plugin::PluginPackageSpec package_spec;
    package_spec.plugin = package;
    package_spec.nodes.push_back(plugin::PackageNodeContract{
        std::string(plugin::kCoreChainNodeId), plugin::PluginNodeRole::kAlgorithm, std::nullopt,
        plugin::PluginNodeActivationMode::kExecAction});
    package_spec.execution.kind = plugin::PackageExecutionKind::kNativeWorker;
    package_spec.execution.entrypoint = worker.filename().string();
    package_spec.execution.source_executable = worker;
    package.package_spec = plugin::plugin_package_spec_to_json(package_spec);
    package.package_spec_json.clear();
    auto built = plugin::build_apkg_package(package, apkg_path);
    INFO((built.ok() ? "package built" : built.status().message()));
    REQUIRE(built.ok());
    auto installed = engine.install_plugin(apkg_path);
    REQUIRE(installed.ok());
}

void install_identity_composite_package(app::OpenOceanEngine& engine, const TempRoot& temp) {
    const auto asset_id = project::AssetId::parse("22222222-2222-4222-8222-222222222222");
    REQUIRE(asset_id.ok());
    blueprint::Graph graph;
    graph.id = "engine.composite.identity";
    auto input = pin("internal_input", blueprint::PinDirection::kOutput,
                     std::string(plugin::kArithmeticRequestSchemaId));
    input.type_id = std::string(plugin::kArithmeticRequestTypeId);
    blueprint::Node entry;
    entry.id = "entry";
    entry.manifest_node_id = "Builtin.Language";
    entry.language.kind = blueprint::LanguageNodeKind::kEntry;
    entry.outputs.push_back(input);
    REQUIRE(graph.add_node(entry));

    auto output = input;
    output.id = "internal_output";
    output.direction = blueprint::PinDirection::kInput;
    blueprint::Node ret;
    ret.id = "return";
    ret.manifest_node_id = "Builtin.Language";
    ret.language.kind = blueprint::LanguageNodeKind::kReturn;
    ret.inputs.push_back(output);
    REQUIRE(graph.add_node(ret));
    blueprint::Edge edge;
    edge.id = "identity";
    edge.from_node_id = "entry";
    edge.from_pin_id = "internal_input";
    edge.to_node_id = "return";
    edge.to_pin_id = "internal_output";
    REQUIRE(graph.add_edge(edge));

    auto document = blueprint::BlueprintDocument::from_graph(std::move(graph));
    REQUIRE(document.ok());
    project::BlueprintAsset asset;
    asset.asset_id = asset_id.value();
    asset.asset_type = "function_blueprint";
    asset.display_name = "Engine Identity Composite";
    asset.document = document.value();
    asset.language.callable.kind = blueprint::CallableKind::kProcedure;
    asset.language.callable.signature_id = "engine.composite.identity";
    REQUIRE(asset.validate().ok());
    write_text(temp.path / "assets" / "identity.oobp.json", asset.to_json());
    const auto execution_digest = asset.document.compute_execution_digest();
    REQUIRE(execution_digest.ok());

    plugin::PluginPackageSpec spec;
    spec.format = std::string(plugin::kPluginPackageSpecV2Format);
    spec.plugin = plugin::build_arithmetic_example_plugin_package();
    spec.plugin.spec.plugin_id = "openocean.test.composite.identity";
    spec.plugin.spec.name = "Engine Identity Composite";
    spec.nodes.push_back(plugin::PackageNodeContract{
        std::string(plugin::kArithmeticExampleNodeId), plugin::PluginNodeRole::kAlgorithm,
        std::nullopt, plugin::PluginNodeActivationMode::kExecAction});
    spec.execution.kind = plugin::PackageExecutionKind::kBlueprintProgram;
    spec.execution.composite = plugin::CompositeProgramSpec{
        .root_asset_path = "assets/identity.oobp.json",
        .root_asset_id = asset.asset_id.value(),
        .content_digest = asset.document.content_digest,
        .execution_digest = execution_digest.value(),
        .max_call_depth = 8,
        .assets = {},
        .public_bindings =
            {
                {.public_pin_id = "input",
                 .direction = plugin::CompositePortDirection::kInput,
                 .kind = plugin::CompositePortKind::kData,
                 .schema_id = std::string(plugin::kArithmeticRequestSchemaId),
                 .type_id = std::string(plugin::kArithmeticRequestTypeId),
                 .internal_asset_id = asset.asset_id.value(),
                 .internal_node_id = "entry",
                 .internal_pin_id = "internal_input",
                 .field_path = ""},
                {.public_pin_id = "output",
                 .direction = plugin::CompositePortDirection::kOutput,
                 .kind = plugin::CompositePortKind::kData,
                 .schema_id = std::string(plugin::kArithmeticRequestSchemaId),
                 .type_id = std::string(plugin::kArithmeticRequestTypeId),
                 .internal_asset_id = asset.asset_id.value(),
                 .internal_node_id = "return",
                 .internal_pin_id = "internal_output",
                 .field_path = ""},
            },
        .dependencies = {}};
    plugin::CompositeApkgBuildOptions options;
    options.authoring_root = temp.path;
    auto archive = plugin::build_composite_apkg_archive(spec, temp.path / "identity.apkg", options);
    REQUIRE(archive.ok());
    REQUIRE(engine.install_plugin(archive.value().package_root).ok());
}

}  // namespace

TEST_CASE("OpenOceanEngine runs an installed composite Blueprint package through CallFrame",
          "[unit][app][plugin][composite]") {
    TempRoot temp;
    app::OpenOceanEngine engine(engine_config(temp));
    install_identity_composite_package(engine, temp);
    REQUIRE(engine.create_session("composite.engine").ok());
    auto templates = engine.list_blueprint_node_templates();
    REQUIRE(templates.ok());
    const auto templ = std::find_if(
        templates.value().begin(), templates.value().end(),
        [](const auto& item) { return item.plugin_id == "openocean.test.composite.identity"; });
    REQUIRE(templ != templates.value().end());
    REQUIRE(templ->package_execution_kind == "blueprint_program");
    app::CreateNodeFromTemplateRequest create;
    create.session_id = "composite.engine";
    create.template_id = templ->node_template_id;
    auto mutation = engine.create_node_from_template(create);
    REQUIRE(mutation.ok());
    for (const auto& [field, value] :
         std::vector<std::pair<std::string, std::string>>{{"lhs", "3"}, {"rhs", "4"}}) {
        app::UpdateNodeFieldValueRequest update;
        update.session_id = create.session_id;
        update.node_id = mutation.value().created_node_id;
        update.pin_id = "input";
        update.field_path = field;
        update.value_json = value;
        REQUIRE(engine.update_node_field_value(update).ok());
    }
    auto validated = engine.validate_graph(create.session_id);
    REQUIRE(validated.ok());
    REQUIRE(validated.plan.has_value());
    CHECK(validated.plan->language.composite_call_sites.size() == 1U);
    app::RunOptions run;
    run.run_id = "composite-engine-run";
    run.snapshot_path = temp.path / "composite.snapshot.json";
    auto result = engine.run_blocking(create.session_id, run);
    REQUIRE(result.ok());
    std::string diagnostic_text;
    for (const auto& diagnostic : result.value().diagnostics) {
        diagnostic_text += diagnostic.code + ": " + diagnostic.message + " [" + diagnostic.node_id +
                           "/" + diagnostic.pin_id + "]\n";
    }
    INFO(diagnostic_text);
    REQUIRE(result.value().ok());
    auto snapshot = provenance::ProvenanceWriter{}.read_json(run.snapshot_path);
    REQUIRE(snapshot.ok());
    CHECK(snapshot.value().attributes.at("language.composite_call_site_count") == "1");
    CHECK(snapshot.value()
              .attributes
              .at("language.composite." + mutation.value().created_node_id + ".package_digest")
              .size() > 32U);
}

TEST_CASE("OpenOceanEngine compiles composite calls from project-bound Blueprint assets",
          "[unit][app][project][plugin][composite]") {
    TempRoot temp;
    app::OpenOceanEngine engine(engine_config(temp));
    install_identity_composite_package(engine, temp);
    REQUIRE(engine.create_session("composite.authoring").ok());
    auto templates = engine.list_blueprint_node_templates();
    REQUIRE(templates.ok());
    const auto templ = std::find_if(
        templates.value().begin(), templates.value().end(),
        [](const auto& item) { return item.plugin_id == "openocean.test.composite.identity"; });
    REQUIRE(templ != templates.value().end());
    app::CreateNodeFromTemplateRequest create;
    create.session_id = "composite.authoring";
    create.template_id = templ->node_template_id;
    auto mutation = engine.create_node_from_template(create);
    REQUIRE(mutation.ok());
    for (const auto& [field, value] :
         std::vector<std::pair<std::string, std::string>>{{"lhs", "8"}, {"rhs", "5"}}) {
        app::UpdateNodeFieldValueRequest update;
        update.session_id = create.session_id;
        update.node_id = mutation.value().created_node_id;
        update.pin_id = "input";
        update.field_path = field;
        update.value_json = value;
        REQUIRE(engine.update_node_field_value(update).ok());
    }
    auto document = blueprint::BlueprintDocument::from_json(
        engine.export_blueprint_document_json(create.session_id).value());
    REQUIRE(document.ok());

    const auto project_summary =
        engine.create_project(temp.path / "project", "composite-project").value();
    project::BlueprintAsset asset;
    asset.asset_id = project::AssetId::parse("56565656-5656-4656-8656-565656565656").value();
    asset.asset_type = "workflow_blueprint";
    asset.display_name = "Composite Project Workflow";
    asset.document = std::move(document).value();
    REQUIRE(engine
                .create_blueprint_asset(project_summary.project_id, asset,
                                        "Assets/Blueprints/composite.oobp.json", "test", 0)
                .ok());

    REQUIRE(engine.create_session("composite.project").ok());
    REQUIRE(
        engine
            .bind_session_to_asset("composite.project", project_summary.project_id, asset.asset_id)
            .ok());
    auto validated = engine.validate_graph("composite.project");
    INFO((validated.diagnostics.empty() ? std::string{} : validated.diagnostics.front().message));
    REQUIRE(validated.ok());
    REQUIRE(validated.plan.has_value());
    REQUIRE(validated.plan->language.composite_call_sites.size() == 1);

    app::RunOptions run;
    run.run_id = "composite-project-run";
    run.snapshot_path = temp.path / "composite-project.snapshot.json";
    auto result = engine.run_blocking("composite.project", run);
    REQUIRE(result.ok());
    std::string diagnostic_text;
    for (const auto& diagnostic : result.value().diagnostics) {
        diagnostic_text += diagnostic.code + ": " + diagnostic.message + " [" + diagnostic.node_id +
                           "/" + diagnostic.pin_id + "]\n";
    }
    INFO(diagnostic_text);
    REQUIRE(result.value().ok());

    run.run_id = "composite-project-run-cached";
    run.snapshot_path = temp.path / "composite-project-cached.snapshot.json";
    auto cached_result = engine.run_blocking("composite.project", run);
    REQUIRE(cached_result.ok());
    REQUIRE(cached_result.value().ok());
    CHECK(cached_result.value().compile_cache_hit);
    auto cached_snapshot = provenance::ProvenanceWriter{}.read_json(run.snapshot_path);
    REQUIRE(cached_snapshot.ok());
    CHECK(cached_snapshot.value().attributes.at("compile.cache_hit") == "true");

    app::BuildCompositeRequest publish;
    publish.project_id = project_summary.project_id;
    publish.project_root_asset_id = asset.asset_id;
    publish.plugin_id = "openocean.test.project.pipeline";
    publish.plugin_version = "1.0.0";
    publish.display_name = "Project Pipeline";
    publish.output_path = "composites/project-pipeline.apkg";
    auto published = engine.build_composite_package(publish);
    INFO((published.is_error() ? published.status().message() : std::string{}));
    REQUIRE(published.ok());
    REQUIRE(published.value().validation.ok());
    auto published_package = plugin::inspect_apkg_package(published.value().package_path);
    REQUIRE(published_package.ok());
    const auto package_spec_file =
        std::find_if(published_package.value().files.begin(), published_package.value().files.end(),
                     [](const auto& file) { return file.relative_path == "package-spec.json"; });
    REQUIRE(package_spec_file != published_package.value().files.end());
    auto package_spec = plugin::plugin_package_spec_from_json(package_spec_file->content);
    REQUIRE(package_spec.ok());
    REQUIRE(package_spec.value().execution.composite.has_value());
    REQUIRE(package_spec.value().execution.composite->root_asset_id == asset.asset_id.value());
    REQUIRE(package_spec.value().execution.composite->dependencies.size() == 1);
    CHECK(package_spec.value().execution.composite->dependencies.front().plugin_id ==
          "openocean.test.composite.identity");

    REQUIRE(engine.install_plugin(published.value().package_path).ok());
    REQUIRE(engine.create_session("composite.republished").ok());
    templates = engine.list_blueprint_node_templates();
    REQUIRE(templates.ok());
    const auto published_template =
        std::find_if(templates.value().begin(), templates.value().end(),
                     [&](const auto& item) { return item.plugin_id == publish.plugin_id; });
    REQUIRE(published_template != templates.value().end());
    app::CreateNodeFromTemplateRequest create_published;
    create_published.session_id = "composite.republished";
    create_published.template_id = published_template->node_template_id;
    REQUIRE(engine.create_node_from_template(create_published).ok());
    auto republished_validation = engine.validate_graph(create_published.session_id);
    INFO((republished_validation.diagnostics.empty()
              ? std::string{}
              : republished_validation.diagnostics.front().message));
    REQUIRE(republished_validation.ok());
    app::RunOptions republished_run;
    republished_run.run_id = "composite-republished-run";
    republished_run.snapshot_path = temp.path / "composite-republished.snapshot.json";
    auto republished_result = engine.run_blocking(create_published.session_id, republished_run);
    INFO((republished_result.is_error()
              ? republished_result.status().message()
              : (republished_result.value().diagnostics.empty()
                     ? std::string{}
                     : republished_result.value().diagnostics.front().message)));
    REQUIRE(republished_result.ok());
    REQUIRE(republished_result.value().ok());
}

TEST_CASE("OpenOceanEngine derives inspects and rebuilds immutable composite packages",
          "[unit][app][project][plugin][composite][builder]") {
    TempRoot temp;
    auto config = engine_config(temp);
    config.export_root = temp.path / "exports";
    app::OpenOceanEngine engine(config);
    install_identity_composite_package(engine, temp);

    auto inspection = engine.inspect_composite_package("openocean.test.composite.identity");
    INFO((inspection.is_error() ? inspection.status().message() : std::string{}));
    REQUIRE(inspection.ok());
    REQUIRE(inspection.value().assets.size() == 1);
    REQUIRE(inspection.value().asset_documents.size() == 1);
    const auto inspected_asset = nlohmann::json::parse(
        inspection.value().asset_documents.at(inspection.value().root_asset_id));
    REQUIRE(inspected_asset.at("asset_id") == inspection.value().root_asset_id);
    REQUIRE(inspected_asset.contains("document"));
    REQUIRE(inspection.value().public_bindings.size() == 2);
    auto dependencies = engine.resolve_package_dependency_graph(inspection.value().plugin_id,
                                                                inspection.value().plugin_version);
    REQUIRE(dependencies.ok());
    REQUIRE(dependencies.value().nodes.size() == 1);

    const auto project_summary =
        engine.create_project(temp.path / "derived-project", "derived").value();
    app::DeriveCompositeRequest derive;
    derive.project_id = project_summary.project_id;
    derive.plugin_id = inspection.value().plugin_id;
    derive.plugin_version = inspection.value().plugin_version;
    derive.author = "test";
    auto derived = engine.derive_composite_to_project(derive);
    REQUIRE(derived.ok());
    REQUIRE(derived.value().asset_ids.size() == 1);
    auto asset =
        engine.get_blueprint_asset(project_summary.project_id, derived.value().root_asset_id);
    REQUIRE(asset.ok());
    CHECK(asset.value().document.graph.metadata.ui.at("openocean.source.package_digest") ==
          inspection.value().package_digest);

    app::BuildCompositeRequest build;
    build.project_id = project_summary.project_id;
    build.source_plugin_id = inspection.value().plugin_id;
    build.source_plugin_version = inspection.value().plugin_version;
    build.plugin_id = "openocean.test.composite.derived";
    build.plugin_version = "1.1.0";
    build.display_name = "Derived Composite";
    build.output_path = "composites/derived.apkg";
    auto rebuilt = engine.build_composite_package(build);
    INFO((rebuilt.is_error() ? rebuilt.status().message() : std::string{}));
    REQUIRE(rebuilt.ok());
    REQUIRE(rebuilt.value().validation.ok());
    REQUIRE(std::filesystem::is_regular_file(rebuilt.value().package_path));
    auto package = plugin::inspect_apkg_package(rebuilt.value().package_path);
    REQUIRE(package.ok());
    CHECK(package.value().manifest.plugin_id == build.plugin_id);
    CHECK(package.value().manifest.version == build.plugin_version);

    build.plugin_version = "1.2.0";
    build.output_path = temp.path / "outside.apkg";
    REQUIRE(engine.build_composite_package(build).is_error());
}

TEST_CASE("published composite executes its locked process plugin inside a CallFrame",
          "[unit][app][project][plugin][composite][process]") {
    TempRoot temp;
    app::OpenOceanEngine engine(engine_config(temp));
    install_mock_process_package(engine, temp.path / "core-chain.apkg");
    auto graph = plugin::load_installed_sample_graph(temp.path / "plugin_store",
                                                     "openocean.example.core_chain");
    auto payload = plugin::load_installed_sample_payload(temp.path / "plugin_store",
                                                         "openocean.example.core_chain");
    REQUIRE(graph.ok());
    REQUIRE(payload.ok());
    auto document = blueprint::BlueprintDocument::from_graph(std::move(graph).value());
    REQUIRE(document.ok());
    document.value().node_payloads["sample_node"] =
        nlohmann::json::parse(std::string(payload.value().begin(), payload.value().end()));
    REQUIRE(document.value().refresh_content_digest().ok());

    const auto project_summary =
        engine.create_project(temp.path / "process-project", "process-project").value();
    project::BlueprintAsset asset;
    asset.asset_id = project::AssetId::parse("67676767-6767-4676-8676-676767676767").value();
    asset.asset_type = "workflow_blueprint";
    asset.display_name = "Process Composite Workflow";
    asset.document = std::move(document).value();
    REQUIRE(engine
                .create_blueprint_asset(project_summary.project_id, asset,
                                        "Assets/Blueprints/process.oobp.json", "test", 0)
                .ok());

    app::BuildCompositeRequest publish;
    publish.project_id = project_summary.project_id;
    publish.project_root_asset_id = asset.asset_id;
    publish.plugin_id = "openocean.test.process.pipeline";
    publish.plugin_version = "1.0.0";
    publish.display_name = "Process Pipeline";
    publish.output_path = "composites/process-pipeline.apkg";
    auto published = engine.build_composite_package(publish);
    INFO((published.is_error() ? published.status().message() : std::string{}));
    REQUIRE(published.ok());
    REQUIRE(published.value().validation.ok());
    REQUIRE(engine.install_plugin(published.value().package_path).ok());

    REQUIRE(engine.create_session("process.composite").ok());
    auto templates = engine.list_blueprint_node_templates();
    REQUIRE(templates.ok());
    const auto composite_template =
        std::find_if(templates.value().begin(), templates.value().end(),
                     [&](const auto& item) { return item.plugin_id == publish.plugin_id; });
    REQUIRE(composite_template != templates.value().end());
    app::CreateNodeFromTemplateRequest create;
    create.session_id = "process.composite";
    create.template_id = composite_template->node_template_id;
    const auto created_node = engine.create_node_from_template(create);
    REQUIRE(created_node.ok());
    const auto validation = engine.validate_graph(create.session_id);
    REQUIRE(validation.ok());
    REQUIRE(validation.plan.has_value());
    REQUIRE(validation.plan->language.composite_call_sites.size() == 1U);
    const auto& dependency_facts =
        validation.plan->language.composite_call_sites.front().dependencies;
    REQUIRE(dependency_facts.size() == 1U);
    CHECK(dependency_facts.front().plugin_id == plugin::kCoreChainPluginId);
    CHECK(dependency_facts.front().plugin_version == plugin::kCoreChainPluginVersion);
    CHECK(compiler::ExecutionPlan::from_json(validation.plan->to_json()) == *validation.plan);

    app::RunOptions run;
    run.run_id = "process-composite-run";
    run.snapshot_path = temp.path / "process-composite.snapshot.json";
    auto result = engine.run_blocking(create.session_id, run);
    INFO((result.is_error()
              ? result.status().message()
              : (result.value().diagnostics.empty() ? std::string{}
                                                    : result.value().diagnostics.front().message)));
    REQUIRE(result.ok());
    REQUIRE(result.value().ok());

    provenance::ProvenanceWriter writer;
    auto snapshot = writer.read_json(run.snapshot_path);
    REQUIRE(snapshot.ok());
    const auto& attributes = snapshot.value().attributes;
    const auto prefix =
        std::string("language.composite.") + created_node.value().created_node_id + ".";
    REQUIRE(attributes.at(prefix + "dependency.count") == "1");
    REQUIRE(attributes.at(prefix + "dependency.0.plugin_id") == plugin::kCoreChainPluginId);
    REQUIRE(attributes.at(prefix + "dependency.0.plugin_version") ==
            plugin::kCoreChainPluginVersion);
    REQUIRE(attributes.at(prefix + "dependency.0.package_digest").size() > 32U);
    REQUIRE(attributes.at(prefix + "dependency.0.interface_hash").size() > 32U);
}

TEST_CASE("OpenOceanEngine manages sessions and graph patches", "[unit][app][facade]") {
    TempRoot temp;
    app::OpenOceanEngine engine(engine_config(temp));

    auto created = engine.create_session("ui.session");
    REQUIRE(created.ok());
    REQUIRE(created.value().lifecycle == app::SessionLifecycle::kIdle);
    REQUIRE(engine.create_session("ui.session").is_error());
    REQUIRE(engine.create_session("bad id with spaces").is_error());

    const auto set_graph_status = engine.set_graph_json("ui.session", minimal_graph().to_json());
    INFO(set_graph_status.message());
    INFO(set_graph_status.field_path());
    REQUIRE(set_graph_status.ok());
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

TEST_CASE("OpenOceanEngine stores BlueprintDocument and applies patches atomically",
          "[unit][app][facade][blueprint_document][defensive]") {
    TempRoot temp;
    app::OpenOceanEngine engine(engine_config(temp));
    REQUIRE(engine.create_session("document.session", minimal_graph()).ok());

    auto before = engine.export_blueprint_document_json("document.session");
    REQUIRE(before.ok());
    auto before_json = nlohmann::json::parse(before.value());
    REQUIRE(before_json.at("revision") == 0);

    app::GraphPatch broken;
    broken.expected_revision = 0;
    app::GraphPatchOperation add_node;
    add_node.kind = app::GraphPatchKind::kAddNode;
    add_node.node = minimal_node("should_rollback");
    broken.operations.push_back(std::move(add_node));
    app::GraphPatchOperation invalid_payload;
    invalid_payload.kind = app::GraphPatchKind::kSetNodePayloadJson;
    invalid_payload.node_id = "node_a";
    invalid_payload.payload_json = "{not-json";
    broken.operations.push_back(std::move(invalid_payload));

    REQUIRE(engine.apply_graph_patch("document.session", broken).is_error());
    auto after_failure = engine.export_blueprint_document_json("document.session");
    REQUIRE(after_failure.ok());
    REQUIRE(after_failure.value() == before.value());

    app::GraphPatch payload_patch;
    payload_patch.expected_revision = 0;
    app::GraphPatchOperation payload;
    payload.kind = app::GraphPatchKind::kSetNodePayloadJson;
    payload.node_id = "node_a";
    payload.payload_json = R"({"lhs":1,"rhs":1})";
    payload_patch.operations.push_back(std::move(payload));
    REQUIRE(engine.apply_graph_patch("document.session", payload_patch).ok());

    auto with_payload = engine.export_blueprint_document_json("document.session");
    REQUIRE(with_payload.ok());
    auto payload_json = nlohmann::json::parse(with_payload.value());
    REQUIRE(payload_json.at("revision") == 1);
    REQUIRE(payload_json.at("node_payloads").at("node_a").at("lhs") == 1);
    const auto content_digest = payload_json.at("content_digest").get<std::string>();
    REQUIRE_FALSE(content_digest.empty());

    app::GraphPatch stale;
    stale.expected_revision = 0;
    REQUIRE(engine.apply_graph_patch("document.session", stale).is_error());

    app::GraphPatch no_op;
    no_op.expected_revision = 1;
    REQUIRE(engine.apply_graph_patch("document.session", no_op).ok());
    auto after_no_op = engine.export_blueprint_document_json("document.session");
    REQUIRE(after_no_op.ok());
    REQUIRE(nlohmann::json::parse(after_no_op.value()).at("revision") == 1);

    app::OpenOceanEngine restored(engine_config(temp));
    REQUIRE(restored.create_session("restored.session").ok());
    REQUIRE(restored.set_blueprint_document_json("restored.session", with_payload.value()).ok());
    auto round_trip = restored.export_blueprint_document_json("restored.session");
    REQUIRE(round_trip.ok());
    REQUIRE(round_trip.value() == with_payload.value());
}

TEST_CASE("OpenOceanEngine invalidates cache when Blueprint node payload changes",
          "[unit][app][blueprint_document][cache][regression]") {
    TempRoot temp;
    app::OpenOceanEngine engine(engine_config(temp));
    REQUIRE(engine.create_session("cache.document.session", builtin_control_sink_graph()).ok());

    auto set_payloads = [&](double value, std::uint64_t expected_revision) {
        app::GraphPatch patch;
        patch.expected_revision = expected_revision;
        app::GraphPatchOperation control;
        control.kind = app::GraphPatchKind::kSetNodePayloadJson;
        control.node_id = "freq_control";
        control.payload_json = nlohmann::json{{"value", value}}.dump();
        patch.operations.push_back(std::move(control));
        app::GraphPatchOperation sink;
        sink.kind = app::GraphPatchKind::kSetNodePayloadJson;
        sink.node_id = "save_json";
        sink.payload_json = R"({"path":"cache_result.json"})";
        patch.operations.push_back(std::move(sink));
        return engine.apply_graph_patch("cache.document.session", patch);
    };
    REQUIRE(set_payloads(1.0, 0).ok());

    const auto shared_cache = temp.path / "shared_cache";
    auto run = [&](std::string run_id) {
        app::RunOptions options;
        options.run_id = std::move(run_id);
        options.workflow_name = "Blueprint cache identity regression";
        options.cache_root = shared_cache;
        options.snapshot_path = temp.path / (options.run_id + ".snapshot.json");
        return engine.run_blocking("cache.document.session", options);
    };

    auto first = run("cache-document-one");
    REQUIRE(first.ok());
    REQUIRE(first.value().ok());
    REQUIRE(first.value().execution.skipped_by_cache == 0);

    REQUIRE(set_payloads(9.0, 1).ok());
    auto changed = run("cache-document-nine");
    INFO((changed.ok() ? "run returned" : changed.status().message()));
    REQUIRE(changed.ok());
    REQUIRE(changed.value().ok());
    REQUIRE(changed.value().execution.skipped_by_cache == 0);
    const auto changed_output =
        temp.path / "workspace" / "artifacts" / "cache-document-nine" / "cache_result.json";
    REQUIRE(nlohmann::json::parse(read_text(changed_output)).at("value") == 9.0);

    auto repeated = run("cache-document-nine-repeat");
    INFO((repeated.ok() ? "run returned" : repeated.status().message()));
    REQUIRE(repeated.ok());
    REQUIRE(repeated.value().ok());
    REQUIRE(repeated.value().execution.skipped_by_cache > 0);

    provenance::ProvenanceWriter writer;
    auto snapshot = writer.read_json(temp.path / "cache-document-nine.snapshot.json");
    REQUIRE(snapshot.ok());
    REQUIRE_FALSE(snapshot.value().attributes.at("blueprint.content_digest").empty());
    const auto control_node =
        std::find_if(snapshot.value().nodes.begin(), snapshot.value().nodes.end(),
                     [](const auto& node) { return node.node_id == "freq_control"; });
    REQUIRE(control_node != snapshot.value().nodes.end());
    REQUIRE_FALSE(control_node->attributes.at("configuration_digest").empty());
}

TEST_CASE("OpenOceanEngine authoring rejects unregistered pin types before replacing a graph",
          "[unit][app][compiler][strict][defensive]") {
    TempRoot temp;
    app::OpenOceanEngine engine(engine_config(temp));
    auto graph = builtin_control_sink_graph();
    REQUIRE(engine.create_session("strict.session", graph).ok());

    app::GraphPatch payloads;
    app::GraphPatchOperation value;
    value.kind = app::GraphPatchKind::kSetNodePayloadJson;
    value.node_id = "freq_control";
    value.payload_json = R"({"value":1})";
    payloads.operations.push_back(std::move(value));
    app::GraphPatchOperation sink;
    sink.kind = app::GraphPatchKind::kSetNodePayloadJson;
    sink.node_id = "save_json";
    sink.payload_json = R"({"path":"strict.json"})";
    payloads.operations.push_back(std::move(sink));
    REQUIRE(engine.apply_graph_patch("strict.session", payloads).ok());
    REQUIRE(engine.validate_graph("strict.session").ok());

    const auto before = engine.export_blueprint_document_json("strict.session");
    REQUIRE(before.ok());
    graph.find_node("freq_control")->outputs.front().type_id = "unregistered.type";
    const auto rejected = engine.set_graph_json("strict.session", graph.to_json());
    REQUIRE_FALSE(rejected.ok());
    REQUIRE(rejected.code() == ErrorCode::kSchemaViolation);
    REQUIRE(engine.export_blueprint_document_json("strict.session").value() == before.value());
    REQUIRE(engine.validate_graph("strict.session").ok());
}

TEST_CASE("OpenOceanEngine installs plugins, resolves runtime, and runs through Runner",
          "[unit][app][facade][plugin][runtime_host][oob]") {
    TempRoot temp;
    app::OpenOceanEngine engine(engine_config(temp));
    install_mock_process_package(engine, temp.path / "core-chain.apkg");

    auto plugins = engine.list_plugins();
    REQUIRE(plugins.ok());
    REQUIRE(plugins.value().size() == 1);
    REQUIRE(plugins.value().front().plugin_id == "openocean.example.core_chain");

    auto resolved = engine.resolve_plugin_runtime("openocean.example.core_chain");
    REQUIRE(resolved.ok());
    REQUIRE(resolved.value().spec.pool_key.plugin_id == "openocean.example.core_chain");
    REQUIRE(resolved.value().spec.pool_key.protocol_version == "openocean.process_worker.v3");

    auto graph = plugin::load_installed_sample_graph(temp.path / "plugin_store",
                                                     "openocean.example.core_chain");
    REQUIRE(graph.ok());
    auto payload = plugin::load_installed_sample_payload(temp.path / "plugin_store",
                                                         "openocean.example.core_chain");
    REQUIRE(payload.ok());

    auto session = engine.create_session("process.session", std::move(graph).value());
    REQUIRE(session.ok());

    app::GraphPatch patch;
    app::GraphPatchOperation payload_patch;
    payload_patch.kind = app::GraphPatchKind::kSetNodePayloadJson;
    payload_patch.node_id = "sample_node";
    payload_patch.payload_json = std::string(payload.value().begin(), payload.value().end());
    patch.operations.push_back(std::move(payload_patch));
    REQUIRE(engine.apply_graph_patch("process.session", patch).ok());

    app::RunOptions options;
    options.run_id = "facade-oob-run";
    options.workflow_name = "Facade process plugin smoke";
    options.snapshot_path = temp.path / "facade_snapshot.json";
    options.report_path = temp.path / "facade_report.html";
    options.write_report = true;

    auto status = engine.run_blocking("process.session", options);
    REQUIRE(status.ok());
    REQUIRE(status.value().ok());
    REQUIRE(std::filesystem::is_regular_file(options.snapshot_path));
    REQUIRE(std::filesystem::is_regular_file(options.report_path));

    auto events = engine.events_since("facade-oob-run", 0, 1);
    REQUIRE(events.ok());
    REQUIRE(events.value().events.size() == 1);
    REQUIRE(events.value().next_sequence == events.value().events.back().sequence);
    if (!events.value().exhausted) {
        const auto next = engine.events_since("facade-oob-run", events.value().next_sequence, 1);
        REQUIRE(next.ok());
        REQUIRE(next.value().events.size() == 1);
        REQUIRE(next.value().events.front().sequence > events.value().next_sequence);
    }

    provenance::ProvenanceWriter writer;
    auto snapshot = writer.read_json(options.snapshot_path);
    REQUIRE(snapshot.ok());
    REQUIRE(snapshot.value().metadata.run_id == "facade-oob-run");
    REQUIRE(snapshot.value().nodes.size() == 1);
    REQUIRE(snapshot.value().nodes.front().node_id == "sample_node");
    REQUIRE(snapshot.value().nodes.front().completed);
    REQUIRE_FALSE(snapshot.value().nodes.front().failed);
    REQUIRE(snapshot.value().nodes.front().plugin_id == "openocean.example.core_chain");
    const auto attrs = snapshot.value().nodes.front().attributes;
    REQUIRE(attrs.at("process.worker.plugin_id") == "openocean.example.core_chain");
    REQUIRE(attrs.at("process.worker.protocol") == "openocean.process_worker.v3");
    REQUIRE(attrs.at("stable_abi.schema_id") == "openocean.core_chain.sum_request.v1");
    REQUIRE(read_text(options.report_path).find("openocean.example.core_chain") !=
            std::string::npos);
}

TEST_CASE("OpenOceanEngine exposes backend socket templates and creates graph socket mutations",
          "[unit][app][facade][socket][plugin]") {
    TempRoot temp;
    app::OpenOceanEngine engine(engine_config(temp));

    auto builtin_templates = engine.list_blueprint_node_templates();
    REQUIRE(builtin_templates.ok());
    REQUIRE(std::all_of(builtin_templates.value().begin(), builtin_templates.value().end(),
                        [](const app::BlueprintNodeTemplate& templ) {
                            return !templ.plugin_display_name.empty();
                        }));
    REQUIRE(std::any_of(builtin_templates.value().begin(), builtin_templates.value().end(),
                        [](const app::BlueprintNodeTemplate& templ) {
                            return templ.manifest_node_id == "Builtin.Value.Number";
                        }));
    REQUIRE(std::any_of(builtin_templates.value().begin(), builtin_templates.value().end(),
                        [](const app::BlueprintNodeTemplate& templ) {
                            return templ.manifest_node_id == "Builtin.Sink.SaveArtifact";
                        }));

    install_mock_process_package(engine, temp.path / "core-chain.apkg");
    auto templates = engine.list_blueprint_node_templates();
    REQUIRE(templates.ok());
    const auto plugin_template =
        std::find_if(templates.value().begin(), templates.value().end(),
                     [](const app::BlueprintNodeTemplate& templ) {
                         return templ.plugin_id == "openocean.example.core_chain" &&
                                templ.manifest_node_id == "Example.CoreChain.Sum";
                     });
    REQUIRE(plugin_template != templates.value().end());
    REQUIRE_FALSE(plugin_template->plugin_display_name.empty());
    REQUIRE(std::any_of(plugin_template->sockets.begin(), plugin_template->sockets.end(),
                        [](const app::BlueprintSocketDescriptor& socket) {
                            return socket.direction == app::SocketDirection::kInput &&
                                   socket.pin_id == "input" && socket.field_path == "lhs" &&
                                   socket.widget == "number";
                        }));
    REQUIRE(std::any_of(plugin_template->sockets.begin(), plugin_template->sockets.end(),
                        [](const app::BlueprintSocketDescriptor& socket) {
                            return socket.direction == app::SocketDirection::kOutput &&
                                   socket.pin_id == "output" && socket.field_path == "result";
                        }));
    REQUIRE(plugin_template->activation_mode == "exec_action");
    REQUIRE(std::any_of(plugin_template->sockets.begin(), plugin_template->sockets.end(),
                        [](const app::BlueprintSocketDescriptor& socket) {
                            return socket.direction == app::SocketDirection::kInput &&
                                   socket.pin_id == "in" && socket.socket_kind == "exec";
                        }));
    REQUIRE(std::any_of(plugin_template->sockets.begin(), plugin_template->sockets.end(),
                        [](const app::BlueprintSocketDescriptor& socket) {
                            return socket.direction == app::SocketDirection::kOutput &&
                                   socket.pin_id == "failed" && socket.socket_kind == "exec";
                        }));

    auto graph = plugin::load_installed_sample_graph(temp.path / "plugin_store",
                                                     "openocean.example.core_chain");
    REQUIRE(graph.ok());
    auto payload = plugin::load_installed_sample_payload(temp.path / "plugin_store",
                                                         "openocean.example.core_chain");
    REQUIRE(payload.ok());
    REQUIRE(engine.create_session("socket.session", std::move(graph).value()).ok());

    app::GraphPatch patch;
    app::GraphPatchOperation payload_patch;
    payload_patch.kind = app::GraphPatchKind::kSetNodePayloadJson;
    payload_patch.node_id = "sample_node";
    payload_patch.payload_json = std::string(payload.value().begin(), payload.value().end());
    patch.operations.push_back(std::move(payload_patch));
    REQUIRE(engine.apply_graph_patch("socket.session", patch).ok());

    app::CreateValueControlRequest control_request;
    control_request.session_id = "socket.session";
    control_request.target_node_id = "sample_node";
    control_request.target_pin_id = "input";
    control_request.target_field = "lhs";
    control_request.value_json = "75.0";
    auto control = engine.create_value_control_for_socket(control_request);
    REQUIRE(control.ok());
    REQUIRE_FALSE(control.value().created_node_id.empty());
    REQUIRE_FALSE(control.value().created_edge_id.empty());

    auto graph_json = nlohmann::json::parse(control.value().graph_json);
    const auto control_node =
        std::find_if(graph_json.at("nodes").begin(), graph_json.at("nodes").end(),
                     [&](const nlohmann::json& node) {
                         return node.at("id") == control.value().created_node_id;
                     });
    REQUIRE(control_node != graph_json.at("nodes").end());
    REQUIRE(control_node->at("manifest_node_id") == "Builtin.Value.Number");
    const auto control_edge =
        std::find_if(graph_json.at("edges").begin(), graph_json.at("edges").end(),
                     [&](const nlohmann::json& edge) {
                         return edge.at("id") == control.value().created_edge_id;
                     });
    REQUIRE(control_edge != graph_json.at("edges").end());
    REQUIRE(control_edge->at("field_bindings").at(0).at("target_path") ==
            nlohmann::json::array({"lhs"}));
    REQUIRE(control_edge->at("field_bindings").at(0).at("source").at("path") ==
            nlohmann::json::array({"value"}));

    REQUIRE(engine.create_value_control_for_socket(control_request).is_error());

    app::CreateValueControlRequest incompatible = control_request;
    incompatible.target_field = "rhs";
    incompatible.control_kind = app::SocketValueKind::kBool;
    incompatible.value_json = "true";
    REQUIRE(engine.create_value_control_for_socket(incompatible).is_error());

    app::CreateSocketSinkRequest sink_request;
    sink_request.session_id = "socket.session";
    sink_request.source_node_id = "sample_node";
    sink_request.source_pin_id = "output";
    sink_request.source_field = "result";
    sink_request.sink_kind = app::SocketSinkKind::kSaveJson;
    sink_request.path = "core_chain_result.json";
    auto sink = engine.create_sink_for_socket(sink_request);
    REQUIRE(sink.ok());
    graph_json = nlohmann::json::parse(sink.value().graph_json);
    const auto sink_node = std::find_if(
        graph_json.at("nodes").begin(), graph_json.at("nodes").end(),
        [&](const nlohmann::json& node) { return node.at("id") == sink.value().created_node_id; });
    REQUIRE(sink_node != graph_json.at("nodes").end());
    REQUIRE(sink_node->at("manifest_node_id") == "Builtin.Sink.SaveJson");

    app::CreateSocketSinkRequest unsafe_sink = sink_request;
    unsafe_sink.path = "../escape.json";
    REQUIRE(engine.create_sink_for_socket(unsafe_sink).is_error());

    auto validation = engine.validate_graph("socket.session");
    std::string validation_messages;
    for (const auto& diagnostic : validation.diagnostics) {
        validation_messages +=
            diagnostic.code + ": " + diagnostic.message + " [" + diagnostic.field_path + "]\n";
    }
    INFO(validation_messages);
    REQUIRE(validation.ok());
}

TEST_CASE("OpenOceanEngine authors hybrid flow nodes and exec connections through high level APIs",
          "[unit][app][facade][hybrid][flow]") {
    TempRoot temp;
    app::OpenOceanEngine engine(engine_config(temp));

    auto templates = engine.list_blueprint_node_templates();
    REQUIRE(templates.ok());
    const auto entry_template =
        std::find_if(templates.value().begin(), templates.value().end(),
                     [](const auto& item) { return item.manifest_node_id == "Flow.Entry"; });
    REQUIRE(entry_template != templates.value().end());
    REQUIRE(entry_template->category == "flow");
    REQUIRE(entry_template->activation_mode == "exec_action");
    REQUIRE(std::any_of(
        entry_template->sockets.begin(), entry_template->sockets.end(),
        [](const auto& socket) { return socket.pin_id == "out" && socket.socket_kind == "exec"; }));

    blueprint::Graph graph;
    graph.id = "hybrid-authoring-graph";
    REQUIRE(engine.create_session("hybrid.authoring", graph).ok());

    app::CreateFlowNodeRequest entry_request{"hybrid.authoring", blueprint::ControlNodeKind::kEntry,
                                             10.0, 20.0};
    REQUIRE_FALSE(engine.create_flow_node(entry_request).ok());
    REQUIRE(engine
                .set_graph_execution_model("hybrid.authoring",
                                           blueprint::GraphExecutionModel::kHybridToken)
                .ok());

    auto entry = engine.create_flow_node(entry_request);
    REQUIRE(entry.ok());
    auto returned = engine.create_flow_node(app::CreateFlowNodeRequest{
        "hybrid.authoring", blueprint::ControlNodeKind::kReturn, 220.0, 20.0});
    REQUIRE(returned.ok());
    auto edge = engine.connect_exec_sockets(
        app::ConnectExecSocketsRequest{"hybrid.authoring", entry.value().created_node_id, "out",
                                       returned.value().created_node_id, "in"});
    REQUIRE(edge.ok());

    auto document_text = engine.export_blueprint_document_json("hybrid.authoring");
    REQUIRE(document_text.ok());
    auto document = blueprint::BlueprintDocument::from_json(document_text.value());
    REQUIRE(document.ok());
    REQUIRE(document.value().graph.execution_model == blueprint::GraphExecutionModel::kHybridToken);
    REQUIRE(document.value().graph.edges.size() == 1);
    REQUIRE(document.value().graph.edges.front().kind == blueprint::EdgeKind::kExec);
    REQUIRE(document.value().graph.find_node(entry.value().created_node_id)->control.kind ==
            blueprint::ControlNodeKind::kEntry);
    REQUIRE_FALSE(engine
                      .connect_exec_sockets(app::ConnectExecSocketsRequest{
                          "hybrid.authoring", entry.value().created_node_id, "out",
                          returned.value().created_node_id, "in"})
                      .ok());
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
    options.write_trace = true;

    auto status = engine.run_blocking("builtin.socket.session", options);
    REQUIRE(status.ok());
    REQUIRE(status.value().ok());
    REQUIRE(std::filesystem::is_regular_file(options.snapshot_path));
    REQUIRE(std::filesystem::is_regular_file(options.report_path));
    REQUIRE(std::filesystem::is_regular_file(status.value().trace_path));
    REQUIRE(status.value().trace_summary.has_value());
    REQUIRE(status.value().trace_summary->critical_event_count >= 6);
    auto trace_summary = engine.trace_summary("builtin-socket-run");
    REQUIRE(trace_summary.ok());
    CHECK(trace_summary.value().payload_digest == status.value().trace_summary->payload_digest);
    trace::TraceEventQuery trace_query;
    trace_query.limit = 2;
    trace_query.channels = {trace::TraceChannel::kNode};
    auto trace_page = engine.trace_events("builtin-socket-run", trace_query);
    REQUIRE(trace_page.ok());
    REQUIRE(trace_page.value().events.size() == 2);
    CHECK_FALSE(trace_page.value().exhausted);
    trace_query.after_sequence = trace_page.value().next_sequence;
    auto next_trace_page = engine.trace_events("builtin-socket-run", trace_query);
    REQUIRE(next_trace_page.ok());
    CHECK(next_trace_page.value().next_sequence >= trace_query.after_sequence);

    const auto saved_path =
        temp.path / "workspace" / "artifacts" / "builtin-socket-run" / "socket_value.json";
    REQUIRE(std::filesystem::is_regular_file(saved_path));
    REQUIRE(nlohmann::json::parse(read_text(saved_path)).at("value") == 75.5);

    provenance::ProvenanceWriter writer;
    auto snapshot = writer.read_json(options.snapshot_path);
    REQUIRE(snapshot.ok());
    REQUIRE(snapshot.value().nodes.size() == 2);
    REQUIRE(snapshot.value().attributes.at("trace.path") == status.value().trace_path.string());
    REQUIRE(snapshot.value().attributes.at("resource.final.quiescent") == "true");
    REQUIRE(snapshot.value().attributes.at("resource.final.active_runs") == "0");
    REQUIRE(status.value().resources.current.observation.quiescent());
    REQUIRE(status.value().resources.peak.active_runs >= 1);
    REQUIRE(status.value().resources.peak.active_thread_tasks >= 1);
    const auto engine_resources = engine.resource_status();
    REQUIRE(engine_resources.current.observation.quiescent());
    REQUIRE(engine_resources.quiescence_status.ok());
    REQUIRE(engine_resources.peak.active_runs >= 1);
    REQUIRE(read_text(options.report_path).find("Builtin.Sink.SaveJson") != std::string::npos);
}

TEST_CASE("OpenOceanEngine owns atomic plugin replacement and removal",
          "[unit][app][facade][plugin][lifecycle]") {
    TempRoot temp;
    app::OpenOceanEngine engine(engine_config(temp));
    const auto apkg_path = temp.path / "core-chain.apkg";
    install_mock_process_package(engine, apkg_path);

    auto duplicate = engine.install_plugin(apkg_path);
    REQUIRE(duplicate.is_error());
    REQUIRE(duplicate.status().code() == ErrorCode::kPluginVersionMismatch);

    auto replacement =
        engine.install_plugin(apkg_path, plugin::PluginInstallMode::kReplaceExisting);
    REQUIRE(replacement.ok());
    REQUIRE(replacement.value().generation >= 2);

    auto removed = engine.uninstall_plugin("openocean.example.core_chain", "1.0.0");
    REQUIRE(removed.ok());
    REQUIRE(removed.value().generation > replacement.value().generation);
    REQUIRE(engine.list_plugins().ok());
    REQUIRE(engine.list_plugins().value().empty());
    REQUIRE(engine.resolve_plugin_runtime("openocean.example.core_chain").is_error());

    auto repeated = engine.uninstall_plugin("openocean.example.core_chain", "1.0.0");
    REQUIRE(repeated.is_error());
    REQUIRE(repeated.status().code() == ErrorCode::kPluginNotFound);
}

TEST_CASE("OpenOceanEngine drives a debug run and persists bounded debug facts",
          "[unit][app][debug][integration]") {
    using namespace std::chrono_literals;
    TempRoot temp;
    app::OpenOceanEngine engine(engine_config(temp));
    REQUIRE(engine.create_session("debug.session", builtin_control_sink_graph()).ok());

    app::GraphPatch patch;
    app::GraphPatchOperation value_payload;
    value_payload.kind = app::GraphPatchKind::kSetNodePayloadJson;
    value_payload.node_id = "freq_control";
    value_payload.payload_json = R"({"value":75.5})";
    patch.operations.push_back(std::move(value_payload));
    app::GraphPatchOperation sink_payload;
    sink_payload.kind = app::GraphPatchKind::kSetNodePayloadJson;
    sink_payload.node_id = "save_json";
    sink_payload.payload_json = R"({"path":"debug_value.json"})";
    patch.operations.push_back(std::move(sink_payload));
    REQUIRE(engine.apply_graph_patch("debug.session", patch).ok());

    debug::DebugSessionConfig debug_config;
    debug_config.debug_session_id = "debug-engine-session";
    debug::DebugBreakpoint breakpoint;
    breakpoint.breakpoint_id = "before-control";
    breakpoint.kind = debug::DebugBreakpointKind::kBeforeNode;
    breakpoint.node_id = "freq_control";
    debug_config.breakpoints = {breakpoint};

    app::RunOptions options;
    options.run_id = "debug-engine-run";
    options.snapshot_path = temp.path / "debug_snapshot.json";
    options.write_trace = true;
    auto started = engine.start_debug_run("debug.session", debug_config, options);
    REQUIRE(started.ok());

    debug::DebugSessionStatus paused;
    for (int attempt = 0; attempt < 500; ++attempt) {
        auto status = engine.debug_status("debug-engine-session");
        REQUIRE(status.ok());
        paused = status.value();
        if (paused.state == debug::DebugSessionState::kPaused) break;
        std::this_thread::sleep_for(2ms);
    }
    REQUIRE(paused.state == debug::DebugSessionState::kPaused);
    CHECK(paused.boundary.node_id == "freq_control");
    REQUIRE_FALSE(engine.trace_summary("debug-engine-run").ok());
    REQUIRE(engine.debug_continue("debug-engine-session").ok());

    app::EngineRunStatus completed;
    for (int attempt = 0; attempt < 1000; ++attempt) {
        auto status = engine.run_status("debug-engine-run");
        REQUIRE(status.ok());
        completed = status.value();
        if (completed.lifecycle == app::SessionLifecycle::kCompleted ||
            completed.lifecycle == app::SessionLifecycle::kFailed ||
            completed.lifecycle == app::SessionLifecycle::kCancelled) {
            break;
        }
        std::this_thread::sleep_for(2ms);
    }
    REQUIRE(completed.ok());

    provenance::ProvenanceWriter writer;
    auto snapshot = writer.read_json(options.snapshot_path);
    REQUIRE(snapshot.ok());
    CHECK(snapshot.value().attributes.at("debug.session_id") == "debug-engine-session");
    CHECK(snapshot.value().attributes.at("debug.breakpoint_hit_count") == "1");
    CHECK(snapshot.value().attributes.at("debug.boundary.node_id") == "freq_control");
    CHECK(snapshot.value().attributes.contains("debug.call_stack_count"));
    CHECK(snapshot.value().attributes.contains("debug.watch_count"));
}

TEST_CASE("OpenOceanEngine materializes bounded failure artifacts before cleanup",
          "[unit][app][resource][defensive]") {
    TempRoot temp;
    const auto config = engine_config(temp);
    app::OpenOceanEngine engine(config);
    REQUIRE(engine.create_session("failure.artifact.session", builtin_control_sink_graph()).ok());

    app::GraphPatch payloads;
    app::GraphPatchOperation control;
    control.kind = app::GraphPatchKind::kSetNodePayloadJson;
    control.node_id = "freq_control";
    control.payload_json = R"({"value":50.0})";
    payloads.operations.push_back(std::move(control));
    app::GraphPatchOperation sink;
    sink.kind = app::GraphPatchKind::kSetNodePayloadJson;
    sink.node_id = "save_json";
    sink.payload_json = R"({"path":"occupied.json"})";
    payloads.operations.push_back(std::move(sink));
    REQUIRE(engine.apply_graph_patch("failure.artifact.session", payloads).ok());

    const std::string run_id = "failure-artifact-run";
    const auto occupied = config.workspace_root / "artifacts" / run_id / "occupied.json";
    write_text(occupied, "do not overwrite");
    app::RunOptions options;
    options.run_id = run_id;
    options.snapshot_path = config.snapshot_root / (run_id + ".json");

    auto result = engine.run_blocking("failure.artifact.session", options);

    REQUIRE(result.ok());
    CHECK(result.value().lifecycle == app::SessionLifecycle::kFailed);
    const auto failure_root = config.snapshot_root / (run_id + ".failure_artifacts");
    CHECK(std::filesystem::is_regular_file(failure_root / "manifest.json"));
    provenance::ProvenanceWriter writer;
    auto snapshot = writer.read_json(options.snapshot_path);
    REQUIRE(snapshot.ok());
    CHECK(snapshot.value().attributes.at("failure_artifacts.manifest") ==
          (failure_root / "manifest.json").generic_string());
    CHECK(snapshot.value().attributes.at("failure_artifacts.copied_files") == "0");
    CHECK(result.value().resources.current.observation.quiescent());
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
    REQUIRE(engine.trace_summary("missing-run").is_error());
    REQUIRE(engine.trace_events("missing-run", {}).is_error());
}

TEST_CASE("OpenOceanEngine graph editing API covers defensive patch matrix",
          "[unit][app][facade][defensive]") {
    TempRoot temp;
    app::OpenOceanEngine engine(engine_config(temp));
    REQUIRE(engine.create_session("patch.session", minimal_graph()).ok());

    REQUIRE(engine.set_graph_json("missing", minimal_graph().to_json()).is_error());
    REQUIRE(engine.set_graph_json("patch.session", "[]").is_error());
    REQUIRE(engine
                .set_graph_json("patch.session",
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
    binding.target_field = "value";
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
    REQUIRE(engine.build_report(temp.path / "missing_snapshot.json", temp.path / "report.html")
                .is_error());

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
TEST_CASE("OpenOceanEngine mutates plugin nodes through high level socket contract",
          "[unit][app][socket][plugin]") {
    TempRoot temp;
    const auto apkg = temp.path / "arithmetic-socket.apkg";
    REQUIRE(
        plugin::build_apkg_package(plugin::build_arithmetic_example_plugin_package(), apkg).ok());
    app::OpenOceanEngine engine(engine_config(temp));
    REQUIRE(engine.install_plugin(apkg).ok());
    REQUIRE(engine.create_session("socket-plugin").ok());

    auto templates = engine.list_blueprint_node_templates();
    REQUIRE(templates.ok());
    const auto it = std::find_if(
        templates.value().begin(), templates.value().end(),
        [](const auto& item) { return item.plugin_id == plugin::kArithmeticExamplePluginId; });
    REQUIRE(it != templates.value().end());

    app::CreateNodeFromTemplateRequest create;
    create.session_id = "socket-plugin";
    create.template_id = it->node_template_id;
    create.position_x = 120.0;
    create.position_y = 80.0;
    auto first = engine.create_node_from_template(create);
    INFO((first.ok() ? "ok" : first.status().message()));
    REQUIRE(first.ok());
    auto second = engine.create_node_from_template(create);
    REQUIRE(second.ok());

    app::UpdateNodeFieldValueRequest value;
    value.session_id = "socket-plugin";
    value.node_id = first.value().created_node_id;
    value.pin_id = "input";
    value.field_path = "lhs";
    value.value_json = "9";
    REQUIRE(engine.update_node_field_value(value).ok());

    app::ConnectBlueprintSocketsRequest connect;
    connect.session_id = "socket-plugin";
    connect.source_node_id = first.value().created_node_id;
    connect.source_pin_id = "output";
    connect.source_field = "sum";
    connect.target_node_id = second.value().created_node_id;
    connect.target_pin_id = "input";
    connect.target_field = "lhs";
    auto connected = engine.connect_blueprint_sockets(connect);
    REQUIRE(connected.ok());
    REQUIRE(engine.remove_blueprint_connection("socket-plugin", connected.value().created_edge_id)
                .ok());
}

TEST_CASE("OpenOceanEngine compatible field linking ignores exec sockets",
          "[unit][app][socket][plugin][control]") {
    TempRoot temp;
    app::OpenOceanEngine engine(engine_config(temp));
    install_mock_process_package(engine, temp.path / "compatible-fields.apkg");
    REQUIRE(engine.create_session("compatible-fields").ok());

    const auto templates = engine.list_blueprint_node_templates();
    REQUIRE(templates.ok());
    const auto process_template =
        std::find_if(templates.value().begin(), templates.value().end(),
                     [](const auto& item) { return item.plugin_id == plugin::kCoreChainPluginId; });
    REQUIRE(process_template != templates.value().end());

    app::CreateNodeFromTemplateRequest create;
    create.session_id = "compatible-fields";
    create.template_id = process_template->node_template_id;
    const auto source = engine.create_node_from_template(create);
    const auto target = engine.create_node_from_template(create);
    REQUIRE(source.ok());
    REQUIRE(target.ok());

    app::ConnectCompatibleFieldsRequest connect;
    connect.session_id = "compatible-fields";
    connect.source_node_id = source.value().created_node_id;
    connect.target_node_id = target.value().created_node_id;
    const auto result = engine.connect_compatible_fields(connect);

    INFO((result.ok() ? "ok" : result.status().message()));
    REQUIRE(result.ok());
    CHECK(result.value().affected_binding_count == 1U);
    const auto graph = nlohmann::json::parse(result.value().graph_json);
    REQUIRE(graph["edges"].size() == 1U);
    CHECK(graph["edges"][0]["kind"] == "data");
    REQUIRE(graph["edges"][0]["field_bindings"].size() == 1U);
    CHECK(graph["edges"][0]["field_bindings"][0]["target_path"] ==
          nlohmann::json::array({"mode"}));
}

TEST_CASE("OpenOceanEngine classifies and recommends adapters from canonical package facts",
          "[unit][app][socket][adapter]") {
    TempRoot temp;
    auto package = plugin::build_arithmetic_example_plugin_package();
    plugin::PluginPackageSpec spec;
    spec.plugin = package;
    spec.execution.kind = plugin::PackageExecutionKind::kNativeWorker;
    spec.execution.entrypoint = "runtime/worker.exe";
    spec.nodes.push_back(plugin::PackageNodeContract{
        package.spec.nodes.front().id,
        plugin::PluginNodeRole::kAdapter,
        plugin::AdapterContract{"demo.raw.v1", "demo.renderable.v1", true, true, false, false},
    });
    package.package_spec_json = plugin::plugin_package_spec_to_json(spec).dump();
    const auto apkg = temp.path / "opaque-name.apkg";
    REQUIRE(plugin::build_apkg_package(package, apkg).ok());

    app::OpenOceanEngine engine(engine_config(temp));
    REQUIRE(engine.install_plugin(apkg).ok());
    auto templates = engine.list_blueprint_node_templates();
    REQUIRE(templates.ok());
    const auto found =
        std::find_if(templates.value().begin(), templates.value().end(),
                     [&](const auto& item) { return item.plugin_id == package.spec.plugin_id; });
    REQUIRE(found != templates.value().end());
    CHECK(found->node_role == "adapter");
    CHECK(found->category == "adapter");
    CHECK(found->adapter_source_schema_id == "demo.raw.v1");
    CHECK(found->adapter_target_schema_id == "demo.renderable.v1");

    auto matches = engine.recommend_adapters("demo.raw.v1", "demo.renderable.v1");
    REQUIRE(matches.ok());
    REQUIRE(matches.value().size() == 1);
    CHECK(matches.value().front().node_template_id == found->node_template_id);
    CHECK(matches.value().front().lossless);
    CHECK(matches.value().front().deterministic);
    REQUIRE(engine.recommend_adapters("demo.raw.v1", "different.v1").value().empty());
    REQUIRE(engine.recommend_adapters("", "demo.renderable.v1").is_error());
}

TEST_CASE("OpenOceanEngine rejects direct sockets with incompatible field semantics",
          "[unit][app][socket][semantic][defensive]") {
    TempRoot temp;
    auto editor = plugin::build_arithmetic_example_plugin_package().spec;
    editor.plugin_id = "openocean.test.semantic-sockets";
    editor.version = "1.0.0";
    for (auto& payload : editor.payloads) {
        for (auto& field : payload.fields) {
            if (field.id == "sum") {
                field.unit = "m";
                field.shape = {2};
                field.semantic_tags = {"quantity:length"};
            } else if (field.id == "lhs") {
                field.unit = "s";
                field.shape = {3};
                field.semantic_tags = {"quantity:duration"};
            }
        }
    }
    auto package = plugin::build_sdk_package_from_spec(
        editor, plugin::SdkExecutorKind::kCommandExecutable, OO_COMMAND_MOCK_TOOL_PATH);
    plugin::PluginPackageSpec package_spec;
    package_spec.plugin = package;
    package_spec.execution.kind = plugin::PackageExecutionKind::kGenericCli;
    package_spec.execution.source_executable = OO_COMMAND_MOCK_TOOL_PATH;
    package_spec.execution.entrypoint = "runtime/command_mock_tool.exe";
    package_spec.execution.cli.stdin_json = true;
    package_spec.execution.cli.stdout_json = true;
    package_spec.nodes.push_back(plugin::PackageNodeContract{
        editor.nodes.front().id, plugin::PluginNodeRole::kAlgorithm, std::nullopt});
    package.package_spec_json = plugin::plugin_package_spec_to_json(package_spec).dump();
    const auto apkg = temp.path / "semantic-sockets.apkg";
    REQUIRE(plugin::build_apkg_package(package, apkg).ok());

    app::OpenOceanEngine engine(engine_config(temp));
    REQUIRE(engine.install_plugin(apkg).ok());
    REQUIRE(engine.create_session("semantic-sockets").ok());
    const auto templates = engine.list_blueprint_node_templates();
    REQUIRE(templates.ok());
    const auto templ =
        std::find_if(templates.value().begin(), templates.value().end(),
                     [&](const auto& item) { return item.plugin_id == editor.plugin_id; });
    REQUIRE(templ != templates.value().end());
    const auto output = std::find_if(templ->sockets.begin(), templ->sockets.end(),
                                     [](const auto& socket) { return socket.field_path == "sum"; });
    REQUIRE(output != templ->sockets.end());
    CHECK(output->unit == "m");
    CHECK(output->shape == std::vector<int>{2});
    CHECK(output->semantic_tags == std::vector<std::string>{"quantity:length"});

    app::CreateNodeFromTemplateRequest create;
    create.session_id = "semantic-sockets";
    create.template_id = templ->node_template_id;
    const auto source = engine.create_node_from_template(create);
    const auto target = engine.create_node_from_template(create);
    REQUIRE(source.ok());
    REQUIRE(target.ok());
    app::ConnectBlueprintSocketsRequest connect;
    connect.session_id = "semantic-sockets";
    connect.source_node_id = source.value().created_node_id;
    connect.source_pin_id = "output";
    connect.source_field = "sum";
    connect.target_node_id = target.value().created_node_id;
    connect.target_pin_id = "input";
    connect.target_field = "lhs";
    const auto result = engine.connect_blueprint_sockets(connect);
    REQUIRE(result.is_error());
    CHECK(result.status().code() == ErrorCode::kTypeMismatch);
}

TEST_CASE("OpenOceanEngine runs an installed declarative generic CLI package",
          "[unit][app][plugin][generic-cli]") {
    TempRoot temp;
    const auto editor = plugin::build_arithmetic_example_plugin_package().spec;
    auto package = plugin::build_sdk_package_from_spec(
        editor, plugin::SdkExecutorKind::kCommandExecutable, OO_COMMAND_MOCK_TOOL_PATH);
    for (auto& descriptor : package.stubs.descriptors) {
        if (descriptor.target != plugin::PluginStubTarget::kCommandExecutable) continue;
        auto decoded_body = plugin::plugin_stub_body(descriptor);
        REQUIRE(decoded_body.ok());
        auto body = std::move(decoded_body).value();
        body["arguments"] = nlohmann::ordered_json::array({"success", "{input}", "{output}"});
        body["executable"] = "runtime/oo_command_mock_tool.exe";
        descriptor.body = std::move(body);
        descriptor.body_json.clear();
    }
    plugin::PluginPackageSpec canonical;
    canonical.plugin = package;
    canonical.execution.kind = plugin::PackageExecutionKind::kGenericCli;
    canonical.execution.entrypoint = "runtime/oo_command_mock_tool.exe";
    canonical.execution.cli.argv_template = {"success", "{input}", "{output}"};
    canonical.execution.cli.output_file_field = "output.json";
    canonical.nodes.push_back(plugin::PackageNodeContract{
        editor.nodes.front().id, plugin::PluginNodeRole::kAlgorithm, std::nullopt});
    package.package_spec_json = plugin::plugin_package_spec_to_json(canonical).dump();
    const auto apkg = temp.path / "generic-engine.apkg";
    REQUIRE(plugin::build_apkg_package(package, apkg).ok());

    app::OpenOceanEngine engine(engine_config(temp));
    REQUIRE(engine.install_plugin(apkg).ok());
    REQUIRE(engine.create_session("generic.cli").ok());
    auto templates = engine.list_blueprint_node_templates();
    REQUIRE(templates.ok());
    const auto found =
        std::find_if(templates.value().begin(), templates.value().end(),
                     [&](const auto& item) { return item.plugin_id == editor.plugin_id; });
    REQUIRE(found != templates.value().end());
    app::CreateNodeFromTemplateRequest create;
    create.session_id = "generic.cli";
    create.template_id = found->node_template_id;
    auto mutation = engine.create_node_from_template(create);
    REQUIRE(mutation.ok());
    for (const auto& [field, value] :
         std::vector<std::pair<std::string, std::string>>{{"lhs", "2"}, {"rhs", "5"}}) {
        app::UpdateNodeFieldValueRequest update;
        update.session_id = "generic.cli";
        update.node_id = mutation.value().created_node_id;
        update.pin_id = "input";
        update.field_path = field;
        update.value_json = value;
        REQUIRE(engine.update_node_field_value(update).ok());
    }
    app::RunOptions run;
    run.run_id = "generic-cli-engine-run";
    run.snapshot_path = temp.path / "generic-cli.snapshot.json";
    auto result = engine.run_blocking("generic.cli", run);
    INFO((result.ok() ? "runner returned" : result.status().message()));
    REQUIRE(result.ok());
    std::string diagnostic_text;
    for (const auto& diagnostic : result.value().diagnostics)
        diagnostic_text += diagnostic.code + ": " + diagnostic.message + "\n";
    CAPTURE(static_cast<int>(result.value().lifecycle), static_cast<int>(result.value().status),
            diagnostic_text, result.value().execution.failed, result.value().execution.cancelled);
    REQUIRE(result.value().ok());
    REQUIRE(std::filesystem::is_regular_file(run.snapshot_path));
}

TEST_CASE("Engine admits four overlapping runs and isolates cancellation and draining",
          "[unit][app][concurrency][defensive]") {
    using namespace std::chrono_literals;
    TempRoot temp;
    auto config = engine_config(temp);
    config.max_concurrent_runs = 4;
    config.thread_pool_workers = 4;
    app::OpenOceanEngine engine(config);
    for (int index = 0; index != 5; ++index) {
        const auto id = std::to_string(index);
        REQUIRE(engine.create_session("session-" + id, builtin_control_sink_graph()).ok());
        app::GraphPatch patch;
        app::GraphPatchOperation value;
        value.kind = app::GraphPatchKind::kSetNodePayloadJson;
        value.node_id = "freq_control";
        value.payload_json = R"({"value":75.5})";
        patch.operations.push_back(value);
        value.node_id = "save_json";
        value.payload_json = "{\"path\":\"value-" + id + ".json\"}";
        patch.operations.push_back(value);
        REQUIRE(engine.apply_graph_patch("session-" + id, patch).ok());
        if (index == 4) break;
        debug::DebugSessionConfig debugging;
        debugging.debug_session_id = "debug-" + id;
        debug::DebugBreakpoint breakpoint;
        breakpoint.breakpoint_id = "hold";
        breakpoint.kind = debug::DebugBreakpointKind::kBeforeNode;
        breakpoint.node_id = "freq_control";
        debugging.breakpoints = {breakpoint};
        app::RunOptions options;
        options.run_id = "run-" + id;
        REQUIRE(engine.start_debug_run("session-" + id, debugging, options).ok());
    }
    for (int index = 0; index != 4; ++index) {
        const auto id = std::to_string(index);
        const auto deadline = std::chrono::steady_clock::now() + 5s;
        bool paused = false;
        while (std::chrono::steady_clock::now() < deadline) {
            auto state = engine.debug_status("debug-" + id);
            REQUIRE(state.ok());
            paused = state.value().state == debug::DebugSessionState::kPaused;
            if (paused) break;
            std::this_thread::sleep_for(2ms);
        }
        REQUIRE(paused);
    }
    app::RunOptions fifth;
    fifth.run_id = "fifth";
    auto rejected = engine.start_run("session-4", fifth);
    REQUIRE(rejected.is_error());
    CHECK(rejected.status().code() == ErrorCode::kResourceExhausted);
    REQUIRE(engine.request_cancel("run-0").ok());
    for (int index = 1; index != 4; ++index) {
        REQUIRE(engine.debug_status("debug-" + std::to_string(index)).value().state ==
                debug::DebugSessionState::kPaused);
        REQUIRE(engine.debug_continue("debug-" + std::to_string(index)).ok());
    }
    for (int index = 0; index != 4; ++index) {
        const auto deadline = std::chrono::steady_clock::now() + 5s;
        bool finished = false;
        app::EngineRunStatus last;
        while (std::chrono::steady_clock::now() < deadline) {
            auto status = engine.run_status("run-" + std::to_string(index));
            REQUIRE(status.ok());
            last = status.value();
            finished = last.lifecycle == app::SessionLifecycle::kCompleted ||
                       last.lifecycle == app::SessionLifecycle::kCancelled ||
                       last.lifecycle == app::SessionLifecycle::kFailed;
            if (finished) break;
            std::this_thread::sleep_for(2ms);
        }
        REQUIRE(finished);
        CHECK(last.status != api::RunnerStatus::kUnknown);
        CHECK(last.lifecycle ==
              (index == 0 ? app::SessionLifecycle::kCancelled : app::SessionLifecycle::kCompleted));
    }
    // A drained run must not shut down the engine's shared computation pool.
    auto result = engine.run_blocking("session-4", fifth);
    REQUIRE(result.ok());
    REQUIRE(result.value().ok());
    const auto late_cancel = engine.request_cancel(fifth.run_id);
    INFO(late_cancel.message());
    REQUIRE(late_cancel.ok());
    REQUIRE(engine.request_pause(fifth.run_id, "late pause").ok());
    REQUIRE(engine.run_status(fifth.run_id).value().lifecycle == app::SessionLifecycle::kCompleted);
}

TEST_CASE(
    "Explicit parent plugin updates preserve call sites and reject stale or incompatible "
    "interfaces",
    "[unit][app][plugin][revision]") {
    TempRoot temp;
    app::OpenOceanEngine engine(engine_config(temp));
    install_mock_process_package(engine, temp.path / "reference-v1.apkg");
    auto editor =
        plugin::build_core_chain_process_worker_package(OO_PROCESS_POOL_MOCK_WORKER_PATH).spec;
    editor.version = "2.0.0";
    auto package = plugin::build_sdk_package_from_spec(
        editor, plugin::SdkExecutorKind::kProcessWorker, OO_PROCESS_POOL_MOCK_WORKER_PATH);
    plugin::PluginPackageSpec spec;
    spec.plugin = package;
    spec.execution.kind = plugin::PackageExecutionKind::kNativeWorker;
    spec.execution.entrypoint =
        "runtime/" + std::filesystem::path(OO_PROCESS_POOL_MOCK_WORKER_PATH).filename().string();
    spec.nodes.push_back(plugin::PackageNodeContract{
        std::string(plugin::kCoreChainNodeId), plugin::PluginNodeRole::kAlgorithm, std::nullopt,
        plugin::PluginNodeActivationMode::kExecAction});
    package.package_spec_json = plugin::plugin_package_spec_to_json(spec).dump();
    REQUIRE(plugin::build_apkg_package(package, temp.path / "reference-v2.apkg").ok());
    REQUIRE(engine.install_plugin(temp.path / "reference-v2.apkg").ok());
    const auto templates = engine.list_blueprint_node_templates().value();
    const auto lookup = [&](std::string_view version) {
        const auto found = std::find_if(templates.begin(), templates.end(), [&](const auto& item) {
            return item.plugin_id == plugin::kCoreChainPluginId && item.plugin_version == version;
        });
        REQUIRE(found != templates.end());
        return found->node_template_id;
    };
    REQUIRE(engine.create_session("reference").ok());
    app::CreateNodeFromTemplateRequest request;
    request.session_id = "reference";
    request.template_id = lookup("1.0.0");
    const auto first = engine.create_node_from_template(request).value().created_node_id;
    const auto second = engine.create_node_from_template(request).value().created_node_id;
    app::GraphPatch patch;
    app::GraphPatchOperation operation;
    operation.kind = app::GraphPatchKind::kAddEdge;
    operation.edge.id = "preserved-edge";
    operation.edge.from_node_id = first;
    operation.edge.from_pin_id = "done";
    operation.edge.to_node_id = second;
    operation.edge.to_pin_id = "in";
    operation.edge.kind = blueprint::EdgeKind::kExec;
    patch.operations.push_back(operation);
    REQUIRE(engine.apply_graph_patch("reference", patch).ok());
    const auto before = blueprint::BlueprintDocument::from_json(
                            engine.export_blueprint_document_json("reference").value())
                            .value();
    request.template_id = lookup("2.0.0");
    request.replace_node_id = first;
    REQUIRE(engine.create_node_from_template(request).is_error());  // revision is mandatory
    request.expected_revision = before.revision;
    auto updated = engine.create_node_from_template(request);
    REQUIRE(updated.ok());
    CHECK(updated.value().updated_node_id == first);
    CHECK(updated.value().affected_binding_count == 1);
    const auto after = blueprint::BlueprintDocument::from_json(
                           engine.export_blueprint_document_json("reference").value())
                           .value();
    CHECK(after.graph.nodes.size() == before.graph.nodes.size());
    CHECK(after.graph.edges == before.graph.edges);
    CHECK(after.graph.find_node(first)->plugin_version == "2.0.0");
    CHECK(after.graph.find_node(second)->plugin_version == "1.0.0");
    REQUIRE(
        engine.create_node_from_template(request).is_error());  // stale revision cannot overwrite
    const auto incompatible = std::find_if(
        templates.begin(), templates.end(),
        [](const auto& item) { return item.manifest_node_id == "Builtin.Value.Number"; });
    REQUIRE(incompatible != templates.end());
    request.template_id = incompatible->node_template_id;
    request.expected_revision = after.revision;
    REQUIRE(engine.create_node_from_template(request).is_error());
    CHECK(engine.export_blueprint_document_json("reference").value() == after.to_json());
}

TEST_CASE("Engine edit transactions reject typed mismatches and preserve incomplete drafts",
          "[unit][app][authoring]") {
    TempRoot temp;
    app::OpenOceanEngine engine(engine_config(temp));
    auto graph = minimal_graph();
    REQUIRE(graph.add_node(minimal_node("node_b")));
    REQUIRE(engine.create_session("typed-draft", graph).ok());
    app::GraphPatch patch;
    app::GraphPatchOperation edge;
    edge.kind = app::GraphPatchKind::kAddEdge;
    edge.edge.id = "typed-edge";
    edge.edge.from_node_id = "node_a";
    edge.edge.from_pin_id = "output";
    edge.edge.to_node_id = "node_b";
    edge.edge.to_pin_id = "input";
    patch.operations = {edge};
    REQUIRE(engine.apply_graph_patch("typed-draft", patch).ok());
    const auto before = engine.export_blueprint_document_json("typed-draft").value();
    app::GraphPatchOperation incompatible;
    incompatible.kind = app::GraphPatchKind::kUpdateNode;
    incompatible.node = minimal_node("node_b");
    incompatible.node.inputs.front().schema_id = "BuiltinSinkSummary";
    incompatible.node.inputs.front().type_id = "builtin.sink_summary";
    patch.operations = {incompatible};
    const auto rejected = engine.apply_graph_patch("typed-draft", patch);
    REQUIRE_FALSE(rejected.ok());
    REQUIRE_FALSE(rejected.field_path().empty());
    REQUIRE_FALSE(rejected.suggestion().empty());
    REQUIRE(engine.export_blueprint_document_json("typed-draft").value() == before);
    // Missing runtime plugin/inputs remain a draft; edit validation does not execute or fill
    // values.
    REQUIRE_FALSE(engine.validate_graph("typed-draft").ok());
}

TEST_CASE("socket kind parsers reject unknown execution intent", "[app][validation]") {
    REQUIRE(app::socket_value_kind_from_string("auto").value() == app::SocketValueKind::kAuto);
    REQUIRE(app::socket_value_kind_from_string("file_path").value() ==
            app::SocketValueKind::kFilePath);
    REQUIRE(app::socket_sink_kind_from_string("plot_preview").value() ==
            app::SocketSinkKind::kPlotPreview);
    for (const auto* invalid : {"", "inspect", "SAVE_JSON"}) {
        const auto result = app::socket_sink_kind_from_string(invalid);
        REQUIRE(result.is_error());
        REQUIRE(result.status().field_path() == "sink_kind");
    }
    REQUIRE(app::socket_value_kind_from_string("numeric").is_error());
}

TEST_CASE("OpenOceanEngine malformed graph imports fail without replacing session state",
          "[app][defensive][authoring]") {
    TempRoot temp;
    app::OpenOceanEngine engine(engine_config(temp));
    REQUIRE(engine.create_session("malformed", builtin_control_sink_graph()).ok());
    const auto before = engine.export_graph_json("malformed").value();
    for (const auto* text :
         {R"({"id":3})", R"({"id":"bad","nodes":[{"id":false}]})", R"({"graph_id":[]})",
          R"({"id":"bad","nodes":{}})", R"({"id":"bad","execution_model":"unknown"})"}) {
        const auto status = engine.set_graph_json("malformed", text);
        REQUIRE_FALSE(status.ok());
        REQUIRE(status.field_path() == "graph_json");
        REQUIRE(engine.export_graph_json("malformed").value() == before);
    }
}

TEST_CASE("OpenOceanEngine cancels a paused checkpoint and releases the authoring session",
          "[unit][app][debug][integration]") {
    using namespace std::chrono_literals;
    TempRoot temp;
    app::OpenOceanEngine engine(engine_config(temp));
    REQUIRE(engine.create_session("debug.session", builtin_control_sink_graph()).ok());

    app::GraphPatch patch;
    app::GraphPatchOperation value_payload;
    value_payload.kind = app::GraphPatchKind::kSetNodePayloadJson;
    value_payload.node_id = "freq_control";
    value_payload.payload_json = R"({"value":75.5})";
    patch.operations.push_back(std::move(value_payload));
    app::GraphPatchOperation sink_payload;
    sink_payload.kind = app::GraphPatchKind::kSetNodePayloadJson;
    sink_payload.node_id = "save_json";
    sink_payload.payload_json = R"({"path":"debug_value.json"})";
    patch.operations.push_back(std::move(sink_payload));
    REQUIRE(engine.apply_graph_patch("debug.session", patch).ok());

    debug::DebugSessionConfig debug_config;
    debug_config.debug_session_id = "debug-engine-session";
    debug::DebugBreakpoint breakpoint;
    breakpoint.breakpoint_id = "before-control";
    breakpoint.kind = debug::DebugBreakpointKind::kBeforeNode;
    breakpoint.node_id = "freq_control";
    debug_config.breakpoints = {breakpoint};

    app::RunOptions options;
    options.run_id = "debug-engine-run";
    options.snapshot_path = temp.path / "debug_snapshot.json";
    options.write_trace = true;
    auto started = engine.start_debug_run("debug.session", debug_config, options);
    REQUIRE(started.ok());

    debug::DebugSessionStatus paused;
    for (int attempt = 0; attempt < 500; ++attempt) {
        auto status = engine.debug_status("debug-engine-session");
        REQUIRE(status.ok());
        paused = status.value();
        if (paused.state == debug::DebugSessionState::kPaused) break;
        std::this_thread::sleep_for(2ms);
    }
    REQUIRE(paused.state == debug::DebugSessionState::kPaused);
    CHECK(paused.boundary.node_id == "freq_control");
    REQUIRE(engine.request_pause("debug-engine-run", "checkpoint before cancellation").ok());
    REQUIRE(engine.debug_continue("debug-engine-session").ok());
    const auto deadline = std::chrono::steady_clock::now() + 5s;
    while (engine.run_status("debug-engine-run").value().lifecycle !=
               app::SessionLifecycle::kPaused &&
           std::chrono::steady_clock::now() < deadline)
        std::this_thread::sleep_for(2ms);
    REQUIRE(engine.run_status("debug-engine-run").value().lifecycle ==
            app::SessionLifecycle::kPaused);
    const auto checkpoint_cancel = engine.request_cancel("debug-engine-run");
    INFO(checkpoint_cancel.message());
    INFO(checkpoint_cancel.field_path());
    REQUIRE(checkpoint_cancel.ok());
    const auto cancelled = engine.run_status("debug-engine-run").value();
    REQUIRE(cancelled.lifecycle == app::SessionLifecycle::kCancelled);
    REQUIRE(cancelled.status != api::RunnerStatus::kUnknown);
    REQUIRE(cancelled.execution.paused == 0);
    REQUIRE(cancelled.execution.cancelled > 0);
    provenance::ProvenanceWriter writer;
    const auto snapshot = writer.read_json(options.snapshot_path);
    REQUIRE(snapshot.ok());
    REQUIRE(snapshot.value().metadata.outcome == provenance::RunOutcome::kCancelled);
    REQUIRE(snapshot.value().attributes.at("checkpoint.abandoned") == "true");
    REQUIRE(engine.resume_run("debug.session", {}).is_error());
    REQUIRE(engine.set_graph_json("debug.session", builtin_control_sink_graph().to_json()).ok());
}

TEST_CASE("Session edit reservations isolate one identity without holding the Engine gate",
          "[unit][app][session][edit-reservation]") {
    TempRoot temp;
    const auto config = engine_config(temp);
    std::mutex gate;
    app::engine::RunPreparation preparation(config,
                                            std::make_shared<process::ProcessWorkerBudget>());
    app::engine::SessionService sessions(gate, preparation);
    REQUIRE(sessions.create_session("reserved", minimal_graph()).ok());
    REQUIRE(sessions.create_session("independent", minimal_graph()).ok());
    {
        auto edit = sessions.begin_edit("reserved");
        REQUIRE(edit.ok());
        auto moved = std::move(edit).value();
        auto read = std::async(std::launch::async, [&] { return sessions.list_sessions(); });
        REQUIRE(read.wait_for(std::chrono::seconds(1)) == std::future_status::ready);
        CHECK(read.get().size() == 2);
        CHECK(sessions.begin_edit("reserved").is_error());
        CHECK_FALSE(sessions.close_session("reserved").ok());
        CHECK(sessions.create_session("reserved", minimal_graph()).is_error());
        auto independent = sessions.begin_edit("independent");
        REQUIRE(independent.ok());
        CHECK(moved.document.graph.id == minimal_graph().id);
    }
    REQUIRE(sessions.close_session("reserved").ok());
    REQUIRE(sessions.create_session("reserved", minimal_graph()).ok());
    REQUIRE(sessions.begin_edit("reserved").ok());
}

TEST_CASE("Failed reserved graph edits roll back and release the session for the next author",
          "[unit][app][session][edit-reservation]") {
    TempRoot temp;
    const auto config = engine_config(temp);
    std::mutex gate;
    app::engine::RunPreparation preparation(config,
                                            std::make_shared<process::ProcessWorkerBudget>());
    app::engine::SessionService sessions(gate, preparation);
    REQUIRE(sessions.create_session("reserved", minimal_graph()).ok());
    const auto before = sessions.export_blueprint_document_json("reserved");
    REQUIRE(before.ok());
    {
        auto edit = sessions.begin_edit("reserved");
        REQUIRE(edit.ok());
        app::GraphPatch patch;
        app::GraphPatchOperation duplicate;
        duplicate.kind = app::GraphPatchKind::kAddNode;
        duplicate.node = minimal_node("node_a");
        patch.operations.push_back(std::move(duplicate));
        CHECK_FALSE(sessions.apply_patch(edit.value(), patch).ok());
        CHECK(sessions.export_blueprint_document_json("reserved").value() == before.value());
    }
    auto next = sessions.begin_edit("reserved");
    REQUIRE(next.ok());
    app::GraphPatch patch;
    patch.expected_revision = next.value().document.revision;
    app::GraphPatchOperation update;
    update.kind = app::GraphPatchKind::kUpdateNode;
    update.node = minimal_node("node_a");
    update.node.display_name = "Updated after rollback";
    patch.operations.push_back(std::move(update));
    REQUIRE(sessions.apply_patch(next.value(), patch).ok());
    CHECK(next.value().document.graph.find_node("node_a")->display_name ==
          "Updated after rollback");
    CHECK(next.value().summary.graph_revision == 1);
}

TEST_CASE("Session edit reservations cannot cross service owners with matching ids and revisions",
          "[unit][app][session][edit-reservation]") {
    TempRoot temp;
    const auto config = engine_config(temp);
    std::mutex first_gate;
    std::mutex second_gate;
    app::engine::RunPreparation preparation(config,
                                            std::make_shared<process::ProcessWorkerBudget>());
    app::engine::SessionService first(first_gate, preparation);
    app::engine::SessionService second(second_gate, preparation);
    REQUIRE(first.create_session("same-id", minimal_graph()).ok());
    REQUIRE(second.create_session("same-id", minimal_graph()).ok());
    auto first_edit = first.begin_edit("same-id");
    auto second_edit = second.begin_edit("same-id");
    REQUIRE(first_edit.ok());
    REQUIRE(second_edit.ok());
    CHECK_FALSE(second.apply_patch(first_edit.value(), {}).ok());
    CHECK_FALSE(second.refresh_edit(first_edit.value()).ok());
    CHECK(first.apply_patch(first_edit.value(), {}).ok());
    CHECK(second.apply_patch(second_edit.value(), {}).ok());
}

TEST_CASE("Compile catalog is scoped to the inspected package closure and shared on hot hits",
          "[unit][app][catalog][performance]") {
    TempRoot temp;
    auto config = engine_config(temp);
    std::filesystem::create_directories(config.plugin_store_root);
    write_text(config.plugin_store_root / "registry.json", "not-json");
    app::engine::RunPreparation preparation(config,
                                            std::make_shared<process::ProcessWorkerBudget>());
    auto inspection =
        std::make_shared<plugin::PackageInspectionSession>(config.performance.metadata_cache_bytes);

    auto first = preparation.build_compile_catalog(inspection);
    REQUIRE(first.ok());
    auto second = preparation.build_compile_catalog(inspection);
    REQUIRE(second.ok());
    CHECK(first.value() == second.value());
    CHECK(first.value()->types.find_type("builtin.value") != nullptr);
}

// Added for the decomposition audit; execution is explicitly deferred by the user.
TEST_CASE("Completed asynchronous run ids cannot replace retained run history",
          "[unit][app][run-identity]") {
    TempRoot temp;
    auto config = engine_config(temp);
    config.max_concurrent_runs = 4;
    app::OpenOceanEngine engine(config);
    REQUIRE(engine.create_session("original", {}).ok());
    REQUIRE(engine.create_session("other", {}).ok());
    app::RunOptions options;
    options.run_id = "retained-run";
    options.write_report = false;
    auto started = engine.start_run("original", options);
    REQUIRE(started.ok());
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    app::EngineRunStatus original;
    do {
        auto state = engine.run_status(options.run_id);
        REQUIRE(state.ok());
        original = state.value();
        if (original.lifecycle != app::SessionLifecycle::kRunning &&
            original.lifecycle != app::SessionLifecycle::kPausing)
            break;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    } while (std::chrono::steady_clock::now() < deadline);
    REQUIRE(original.lifecycle != app::SessionLifecycle::kRunning);
    REQUIRE(original.lifecycle != app::SessionLifecycle::kPausing);
    const auto reused = engine.start_run("other", options);
    REQUIRE(reused.is_error());
    CHECK(reused.status().field_path() == "run_id");
    CHECK(engine.run_status(options.run_id).value().session_id == "original");
    CHECK(engine.run_status(options.run_id).value().lifecycle == original.lifecycle);
    CHECK(engine.resource_status().current.observation.active_runs == 0);
}

TEST_CASE("Maintenance and edit reservations reject run admission without blocking observation",
          "[unit][app][admission]") {
    TempRoot temp;
    app::engine::RunResources resources(engine_config(temp));
    std::mutex gate;
    app::engine::RunPreparation preparation(resources.config, resources.worker_budget,
                                            resources.plugin_store_gate);
    app::engine::SessionService sessions(gate, preparation);
    app::engine::ProjectService projects(resources.config, gate, sessions, preparation);
    app::engine::RunService runs(resources.config, gate, sessions, projects, preparation,
                                 resources);
    REQUIRE(sessions.create_session("reserved", {}).ok());
    {
        auto edit = sessions.begin_edit("reserved");
        REQUIRE(edit.ok());
        auto blocked = runs.start_run("reserved", {});
        REQUIRE(blocked.is_error());
        CHECK(blocked.status().code() == ErrorCode::kResourceExhausted);
        CHECK(runs.read_resources().current.observation.active_runs == 0);
    }
    REQUIRE(runs.begin_maintenance().ok());
    CHECK_FALSE(runs.begin_maintenance().ok());
    auto blocked = runs.start_run("reserved", {});
    CHECK(blocked.is_error());
    CHECK(runs.read_resources().current.observation.active_runs == 0);
    runs.end_maintenance();
    app::RunOptions options;
    options.run_id = "after-reservation";
    options.write_report = false;
    CHECK(runs.run_blocking("reserved", options).ok());
    CHECK(runs.read_resources().current.observation.active_runs == 0);
}

TEST_CASE("Failed plugin installation releases maintenance admission", "[unit][app][maintenance]") {
    TempRoot temp;
    app::OpenOceanEngine engine(engine_config(temp));
    REQUIRE(engine.create_session("after-install-failure", {}).ok());
    CHECK(engine.install_plugin(temp.path / "missing.apkg").is_error());
    app::RunOptions options;
    options.run_id = "after-failed-install";
    options.write_report = false;
    CHECK(engine.run_blocking("after-install-failure", options).ok());
    CHECK(engine.resource_status().current.observation.active_runs == 0);
}

TEST_CASE("Contract ports keep ambiguous matches unbound and commit explicit choices atomically",
          "[unit][app][contract][auto-connect]") {
    TempRoot temp;
    auto editor = plugin::build_arithmetic_example_plugin_package().spec;
    editor.plugin_id = "openocean.test.contract-ports";
    auto& declaration = editor.nodes.front();
    const auto& schema = editor.payloads.front();
    declaration.input_schema_ids = {schema.schema_id};
    declaration.output_schema_ids = {schema.schema_id};
    declaration.input_ports = {{"environment", schema.schema_id, schema.schema_version, "marine"}};
    declaration.output_ports = {{"forecast", schema.schema_id, schema.schema_version, "marine"},
                                {"measurement", schema.schema_id, schema.schema_version, "marine"}};
    SECTION("Original declaration order") {}
    SECTION("Reversed declaration order") {
        std::reverse(declaration.output_ports.begin(), declaration.output_ports.end());
    }
    // Private options are editable but never become graph input pins.
    declaration.parameter_schema_ids = {editor.payloads.back().schema_id};
    const auto package = plugin::build_sdk_package_from_spec(
        editor, plugin::SdkExecutorKind::kCommandExecutable, OO_COMMAND_MOCK_TOOL_PATH);
    REQUIRE(package.ok());
    const auto path = temp.path / "contracts.apkg";
    REQUIRE(plugin::build_apkg_package(package, path).ok());
    app::OpenOceanEngine engine(engine_config(temp));
    REQUIRE(engine.install_plugin(path).ok());
    REQUIRE(engine.create_session("contract-ports").ok());
    const auto templates = engine.list_blueprint_node_templates();
    REQUIRE(templates.ok());
    const auto templ =
        std::find_if(templates.value().begin(), templates.value().end(),
                     [&](const auto& item) { return item.plugin_id == editor.plugin_id; });
    REQUIRE(templ != templates.value().end());
    CHECK(std::any_of(templ->sockets.begin(), templ->sockets.end(), [](const auto& socket) {
        return socket.socket_kind == "parameter" && !socket.connectable;
    }));
    app::CreateNodeFromTemplateRequest create;
    create.session_id = "contract-ports";
    create.template_id = templ->node_template_id;
    const auto source = engine.create_node_from_template(create);
    const auto target = engine.create_node_from_template(create);
    REQUIRE(source.ok());
    REQUIRE(target.ok());
    app::ConnectCompatibleFieldsRequest request;
    request.session_id = create.session_id;
    request.source_node_id = source.value().created_node_id;
    request.target_node_id = target.value().created_node_id;
    request.expected_revision = target.value().session.graph_revision;
    const auto analysis = engine.connect_compatible_fields(request);
    REQUIRE(analysis.ok());
    CHECK(analysis.value().affected_binding_count == 0);
    CHECK(analysis.value().session.graph_revision == request.expected_revision);
    REQUIRE(analysis.value().connection_candidates.size() == 2);
    for (const auto& candidate : analysis.value().connection_candidates)
        CHECK(candidate.status == "ambiguous");
    request.selected_connections = {analysis.value().connection_candidates.back()};
    const auto linked = engine.connect_compatible_fields(request);
    REQUIRE(linked.ok());
    CHECK(linked.value().affected_binding_count == 1);
    const auto graph = nlohmann::json::parse(linked.value().graph_json);
    REQUIRE(graph.at("edges").size() == 1);
    CHECK(graph.at("edges").front().value("field_bindings", nlohmann::json::array()).empty());
    for (const auto& node : graph.at("nodes"))
        for (const auto& input : node.at("inputs"))
            CHECK_FALSE(input.at("id").get<std::string>().starts_with("parameters:"));
    // The same analysis cannot overwrite the input after a revision change.
    CHECK(engine.connect_compatible_fields(request).is_error());
    request.expected_revision = linked.value().session.graph_revision;
    request.selected_connections.clear();
    const auto occupied = engine.connect_compatible_fields(request);
    REQUIRE(occupied.ok());
    CHECK(occupied.value().affected_binding_count == 0);
    for (const auto& candidate : occupied.value().connection_candidates)
        CHECK(candidate.status == "occupied");
    std::swap(request.source_node_id, request.target_node_id);
    const auto reverse = engine.connect_compatible_fields(request);
    REQUIRE(reverse.ok());  // ambiguity alone must not mutate
    request.selected_connections = {reverse.value().connection_candidates.front()};
    CHECK(engine.connect_compatible_fields(request).is_error());  // instantaneous data cycle
}

TEST_CASE("Generic run options cannot reuse a retired debug identity",
          "[app][performance][run-identity]") {
    TempRoot temp;
    const auto config = engine_config(temp);
    {
        app::OpenOceanEngine engine(config);
        REQUIRE(engine.create_session("owner", {}).ok());
        app::RunOptions options;
        options.run_id = "debug-owner";
        options.write_report = false;
        options.debug_config.emplace();
        options.debug_config->debug_session_id = "retained-debug";
        const auto initial = engine.run_blocking("owner", options);
        INFO((initial.ok() ? "run accepted" : initial.status().message()));
        // The deliberately empty graph may fail compilation after admission.
        // Its run/debug identity still belongs to retained history.
        REQUIRE(engine.run_status(options.run_id).ok());
        options.run_id = "debug-reuse";
        const auto refused = engine.start_run("owner", options);
        REQUIRE_FALSE(refused.ok());
        REQUIRE(refused.status().field_path() == "debug_session_id");
    }
    app::OpenOceanEngine reopened(config);
    REQUIRE(reopened.create_session("new-owner", {}).ok());
    app::RunOptions options;
    options.run_id = "after-restart";
    options.write_report = false;
    options.debug_config.emplace();
    options.debug_config->debug_session_id = "retained-debug";
    const auto refused = reopened.run_blocking("new-owner", options);
    REQUIRE_FALSE(refused.ok());
    REQUIRE(refused.status().field_path() == "debug_session_id");
}

TEST_CASE("Run history creates missing directories and roundtrips committed journal",
          "[app][performance][history]") {
    TempRoot temp;
    const auto root = temp.path / "new" / "history";
    app::engine::RunHistory history(root);
    const auto missing_debug = history.debug("new-debug");
    REQUIRE_FALSE(missing_debug.ok());
    REQUIRE(missing_debug.status().code() == ErrorCode::kFileNotFound);
    app::EngineRunStatus status;
    status.run_id = "retained";
    status.session_id = "owner";
    status.lifecycle = app::SessionLifecycle::kFailed;
    app::EngineEvent event;
    event.run_id = status.run_id;
    event.sequence = 1;
    event.type = "run.failed";
    event.message = "expected failure";
    app::engine::RunEventJournal journal(root, status.run_id);
    REQUIRE(journal.append(event).ok());
    REQUIRE(journal.finish().ok());
    app::EngineEvents events;
    events.events.push_back(event);
    events.next_sequence = 2;
    REQUIRE(history.publish(status, events, journal.segment_records()).ok());
    app::engine::RunHistory reopened(root);
    REQUIRE(reopened.status(status.run_id).value().session_id == "owner");
    const auto restored = reopened.events(status.run_id, 0);
    REQUIRE(restored.ok());
    REQUIRE(restored.value().events.size() == 1);
    REQUIRE(restored.value().events.front().message == "expected failure");
    CHECK(restored.value().next_sequence == 1);
    CHECK(restored.value().exhausted);
    const auto tail = reopened.events(status.run_id, 1);
    REQUIRE(tail.ok());
    CHECK(tail.value().events.empty());
    CHECK(tail.value().next_sequence == 1);
    CHECK(tail.value().exhausted);
}

TEST_CASE("Archived event pages use segment ranges and skip old payloads at the tail",
          "[app][performance][history][paging]") {
    TempRoot temp;
    const auto root = temp.path / "history";
    app::engine::RunHistory history(root);
    app::EngineRunStatus status;
    status.run_id = "paged-run";
    status.session_id = "owner";
    status.lifecycle = app::SessionLifecycle::kCompleted;
    app::engine::RunEventJournal journal(root, status.run_id);
    app::EngineEvent event;
    event.run_id = status.run_id;
    event.type = "node.completed";
    for (std::uint64_t sequence = 1; sequence <= 130; ++sequence) {
        event.sequence = sequence;
        event.message = std::to_string(sequence);
        REQUIRE(journal.append(event).ok());
    }
    REQUIRE(journal.finish().ok());
    app::EngineEvents summary;
    summary.next_sequence = 131;
    REQUIRE(history.publish(status, summary, journal.segment_records()).ok());

    const auto page = history.events(status.run_id, 63, 2);
    REQUIRE(page.ok());
    REQUIRE(page.value().events.size() == 2);
    CHECK(page.value().events.front().sequence == 64);
    CHECK(page.value().events.back().sequence == 65);
    CHECK(page.value().next_sequence == 65);
    CHECK_FALSE(page.value().exhausted);

    const auto segment_records = journal.segment_records();
    REQUIRE(segment_records.size() >= 3);
    REQUIRE(segment_records.size() < 130);
    std::uint64_t expected_sequence = 1;
    std::size_t total_records = 0;
    for (const auto& segment : segment_records) {
        CHECK(segment.first_sequence == expected_sequence);
        CHECK(segment.last_sequence >= segment.first_sequence);
        CHECK(segment.count <= 64);
        total_records += segment.count;
        expected_sequence = segment.last_sequence + 1;
    }
    CHECK(total_records == 130);
    const auto segments = journal.segments();
    REQUIRE(std::filesystem::remove(segments.front()));
    const auto empty_tail = history.events(status.run_id, 130, 2);
    REQUIRE(empty_tail.ok());
    CHECK(empty_tail.value().events.empty());
    CHECK(empty_tail.value().next_sequence == 130);
    CHECK(empty_tail.value().exhausted);
    CHECK_FALSE(history.events(status.run_id, 0, 2).ok());
}

TEST_CASE(
    "Transient history publication faults recover without rerunning or changing computation facts",
    "[unit][app][scoped-recovery]") {
    TempRoot temp;
    app::engine::RunResources resources(engine_config(temp));
    std::mutex gate;
    app::engine::RunPreparation preparation(resources.config, resources.worker_budget,
                                            resources.plugin_store_gate);
    app::engine::SessionService sessions(gate, preparation);
    app::engine::ProjectService projects(resources.config, gate, sessions, preparation);
    app::engine::RunService runs(resources.config, gate, sessions, projects, preparation,
                                 resources);
    REQUIRE(sessions.create_session("recovery-session", {}).ok());
    app::RunOptions options;
    options.run_id = "publication-owner";
    blueprint::BlueprintDocument document;
    std::shared_ptr<app::engine::RunRecord> owner;
    {
        std::lock_guard lock(gate);
        auto reserved = runs.begin_run_locked("recovery-session", options, document);
        REQUIRE(reserved.ok());
        owner = std::move(reserved).value();
    }
    const auto business = runs.fail_run(owner, "injected terminal computation failure");
    const auto history_root = resources.config.workspace_root / "run_history";
    write_text(history_root, "temporary storage obstruction");
    runs.publish_history(owner);
    REQUIRE(runs.read_faults().size() == 1);
    CHECK(runs.read_status(options.run_id).value().status == business.status);
    runs.finished_worker(owner);
    REQUIRE(std::filesystem::remove(history_root));
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(4);
    while (!runs.read_faults().empty() && std::chrono::steady_clock::now() < deadline)
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    REQUIRE(runs.read_faults().empty());
    const auto restored = runs.read_status(options.run_id);
    REQUIRE(restored.ok());
    CHECK(restored.value().lifecycle == business.lifecycle);
    CHECK(restored.value().status == business.status);
    CHECK(runs.begin_maintenance().ok());
    runs.end_maintenance();
}

TEST_CASE("A run cleanup fault does not prevent another run publishing and releasing admission",
          "[unit][app][scoped-recovery]") {
    TempRoot temp;
    auto config = engine_config(temp);
    config.max_concurrent_runs = 2;
    app::engine::RunResources resources(config);
    std::mutex gate;
    app::engine::RunPreparation preparation(resources.config, resources.worker_budget,
                                            resources.plugin_store_gate);
    app::engine::SessionService sessions(gate, preparation);
    app::engine::ProjectService projects(resources.config, gate, sessions, preparation);
    app::engine::RunService runs(resources.config, gate, sessions, projects, preparation,
                                 resources);
    REQUIRE(sessions.create_session("faulty", {}).ok());
    REQUIRE(sessions.create_session("healthy", {}).ok());
    app::RunOptions options;
    options.run_id = "cleanup-owner";
    blueprint::BlueprintDocument document;
    std::shared_ptr<app::engine::RunRecord> owner;
    {
        std::lock_guard lock(gate);
        auto reserved = runs.begin_run_locked("faulty", options, document);
        REQUIRE(reserved.ok());
        owner = std::move(reserved).value();
    }
    (void)runs.fail_run(owner, "cleanup fault fixture");
    {
        std::lock_guard lock(gate);
        owner->faults.set(app::engine::RunFaultKind::kCleanup);
    }
    runs.publish_history(owner);
    app::RunOptions independent;
    independent.run_id = "independent-owner";
    independent.write_report = false;
    REQUIRE(runs.run_blocking("healthy", independent).ok());
    REQUIRE(runs.read_status(independent.run_id).ok());
    app::engine::RunHistory history(resources.config.workspace_root / "run_history");
    REQUIRE(history.status(independent.run_id).ok());
    const auto faults = runs.read_faults();
    REQUIRE(faults.size() == 1);
    CHECK(faults.front().at("run_id") == "cleanup-owner");
    CHECK(faults.front().at("scope") == "run");
    runs.finished_worker(owner);
}

TEST_CASE("Event journal retries exact pending records and verifies previously committed segments",
          "[unit][app][scoped-recovery]") {
    TempRoot temp;
    const auto blocked = temp.path / "journal";
    write_text(blocked, "temporarily not a directory");
    app::engine::RunEventJournal journal(blocked, "journal-owner");
    app::EngineEvent event;
    event.run_id = "journal-owner";
    event.message = "retained event";
    event.sequence = 1;
    REQUIRE(journal.append(event).ok());  // submission does not wait for the blocked filesystem
    for (std::uint64_t sequence = 2; sequence <= 65; ++sequence) {
        event.sequence = sequence;
        (void)journal.append(event);  // writer failure is reported while retaining the exact tail
    }
    REQUIRE_FALSE(journal.finish().ok());
    REQUIRE(std::filesystem::remove(blocked));
    REQUIRE(journal.recover(66).ok());
    REQUIRE(journal.segments().size() == 2);
    const auto first = read_text(journal.segments().front());
    CHECK(std::count(first.begin(), first.end(), '\n') == 64);
    CHECK(read_text(journal.segments().back()).find("retained event") != std::string::npos);
    write_text(journal.segments().front(), "modified");
    REQUIRE_FALSE(journal.recover(66).ok());
}

TEST_CASE("Reaper join failures retain ownership and allow explicit retry",
          "[unit][app][reaper-ownership]") {
    TempRoot temp;
    app::engine::RunResources resources(engine_config(temp));
    std::mutex gate;
    app::engine::RunPreparation preparation(resources.config, resources.worker_budget,
                                            resources.plugin_store_gate);
    app::engine::SessionService sessions(gate, preparation);
    app::engine::ProjectService projects(resources.config, gate, sessions, preparation);
    static std::atomic<bool> inject{true};
    inject = true;
    auto probe = +[] {
        if (inject.load()) throw std::runtime_error("injected join failure");
    };
    app::engine::RunService runs(resources.config, gate, sessions, projects, preparation, resources,
                                 probe);
    REQUIRE(sessions.create_session("join-session", {}).ok());
    app::RunOptions options;
    options.run_id = "join-owner";
    blueprint::BlueprintDocument document;
    std::shared_ptr<app::engine::RunRecord> owner;
    {
        std::lock_guard lock(gate);
        auto reserved = runs.begin_run_locked("join-session", options, document);
        REQUIRE(reserved.ok());
        owner = std::move(reserved).value();
    }
    (void)runs.fail_run(owner, "completed fixture");
    owner->worker = std::thread([] {});
    runs.finished_worker(owner);
    auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
    while (runs.read_faults().empty() && std::chrono::steady_clock::now() < deadline)
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    REQUIRE_FALSE(runs.read_faults().empty());
    {
        std::lock_guard lock(gate);
        CHECK(owner->worker.joinable());
        CHECK_FALSE(owner->worker_joined);
        CHECK(owner->admission_owned);
        CHECK_FALSE(owner->recovery_in_progress);
    }
    CHECK(runs.read_faults().front().at("resource") == "worker_thread");
    CHECK_FALSE(runs.begin_maintenance().ok());
    inject = false;
    REQUIRE(runs.retry_faults(options.run_id).ok());
    deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
    while (!runs.read_faults().empty() && std::chrono::steady_clock::now() < deadline)
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    REQUIRE(runs.read_faults().empty());
    {
        std::lock_guard lock(gate);
        CHECK(owner->worker_joined);
        CHECK_FALSE(owner->worker.joinable());
    }
}
