#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <nlohmann/json.hpp>
#include <sstream>
#include <string>
#include <system_error>

#include "openocean/plugin/runtime_resolver.hpp"
#include "openocean/plugin/sdk.hpp"
#include "openocean/runtime/blueprint_language_runtime.hpp"

using namespace openocean;
using namespace openocean::plugin;

namespace {

struct TempRoot {
    TempRoot() {
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        path = std::filesystem::temp_directory_path() /
               ("openocean_runtime_resolver_" + std::to_string(stamp));
        std::filesystem::create_directories(path);
    }

    ~TempRoot() {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
    }

    std::filesystem::path path;
};

void write_text(const std::filesystem::path& path, const std::string& text) {
    std::filesystem::create_directories(path.parent_path());
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    REQUIRE(file.is_open());
    file << text;
}

std::string read_text(const std::filesystem::path& path) {
    std::ifstream file(path, std::ios::binary);
    REQUIRE(file.is_open());
    std::ostringstream buffer;
    buffer << file.rdbuf();
    return buffer.str();
}

std::filesystem::path install_process_package(const TempRoot& temp) {
    const std::filesystem::path worker = OO_PROCESS_POOL_MOCK_WORKER_PATH;
    REQUIRE(std::filesystem::is_regular_file(worker));

    auto package = build_core_chain_process_worker_package(worker.string());
    REQUIRE(package.ok());
    const auto apkg_root = temp.path / "core-chain.apkg";
    auto built = build_apkg_package(package, apkg_root);
    REQUIRE(built.ok());

    PluginInstallOptions options;
    options.plugin_store_root = temp.path / "plugin_store";
    auto installed = install_apkg_package(apkg_root, options);
    REQUIRE(installed.ok());
    return installed.value().install_root;
}

std::filesystem::path install_legacy_process_package(const TempRoot& temp) {
    const std::filesystem::path worker = OO_PROCESS_POOL_MOCK_WORKER_PATH;
    REQUIRE(std::filesystem::is_regular_file(worker));

    auto package = build_core_chain_process_worker_package(worker.string());
    REQUIRE(package.ok());
    const auto descriptor = std::find_if(
        package.stubs.descriptors.begin(), package.stubs.descriptors.end(),
        [](const auto& item) { return item.target == PluginStubTarget::kProcessWorker; });
    REQUIRE(descriptor != package.stubs.descriptors.end());
    descriptor->protocol = "openocean.process_worker.v2";
    auto decoded_body = plugin_stub_body(*descriptor);
    REQUIRE(decoded_body.ok());
    auto body = std::move(decoded_body).value();
    body["protocol"] = descriptor->protocol;
    body["cache_identity_hint"] = "legacy-v2-package";
    descriptor->body = std::move(body);
    descriptor->body_json.clear();

    const auto apkg_root = temp.path / "legacy-core-chain.apkg";
    auto built = build_apkg_package(package, apkg_root);
    REQUIRE(built.ok());

    PluginInstallOptions options;
    options.plugin_store_root = temp.path / "plugin_store";
    auto installed = install_apkg_package(apkg_root, options);
    REQUIRE(installed.ok());
    return installed.value().install_root;
}

RuntimeResolveOptions resolve_options(const TempRoot& temp, artifact::SharedArtifactStore* store) {
    RuntimeResolveOptions options;
    options.plugin_store_root = temp.path / "plugin_store";
    options.plugin_id = "openocean.example.core_chain";
    options.plugin_version = "1.0.0";
    options.process_root = temp.path / "process_root";
    options.shared_artifacts = store;
    return options;
}

artifact::SharedArtifactStore shared_store() {
    artifact::SharedArtifactBudget budget;
    budget.max_total_bytes = 1024U * 1024U;
    budget.max_run_bytes = 1024U * 1024U;
    budget.max_node_bytes = 1024U * 1024U;
    return artifact::SharedArtifactStore(budget, 1);
}

}  // namespace

TEST_CASE("RuntimeResolver: registry listing and lookup are defensive",
          "[unit][plugin][runtime_resolver][defensive]") {
    TempRoot temp;
    REQUIRE(list_installed_plugins(temp.path / "missing_store").is_error());

    const auto store = temp.path / "plugin_store";
    write_text(store / "registry.json", R"({"format":"wrong","packages":[]})");
    REQUIRE(list_installed_plugins(store).is_error());

    write_text(store / "registry.json",
               R"({"format":"openocean.plugin_store.v1","packages":[)"
               R"({"plugin_id":"demo","plugin_version":"1.0.0","abi_version":"abi",)"
               R"("package_digest":"digest","install_root":"relative/install","generation":0},)"
               R"("ignored"]})");
    auto entries = list_installed_plugins(store);
    REQUIRE(entries.ok());
    REQUIRE(entries.value().size() == 2);
    REQUIRE(entries.value().front().plugin_id == "demo");
    REQUIRE(entries.value().front().install_root == store / "relative/install");
    REQUIRE(entries.value().front().generation == 1);
    REQUIRE_FALSE(entries.value().back().discovery_status.ok());

    REQUIRE(find_installed_plugin(store, "demo").ok());
    REQUIRE(find_installed_plugin(store, "demo", "1.0.0").ok());
    REQUIRE(find_installed_plugin(store, "demo", "2.0.0").is_error());
    REQUIRE(find_installed_plugin(store, "missing").is_error());
}

TEST_CASE(
    "RuntimeResolver: installed package resolves optional data-plane facts and rejects unsafe "
    "variants",
    "[unit][plugin][runtime_resolver][defensive]") {
    TempRoot temp;
    const auto install_root = install_process_package(temp);

    auto no_store = resolve_process_worker_runtime(resolve_options(temp, nullptr));
    REQUIRE(no_store.ok());
    REQUIRE(no_store.value().spec.worker.shared_artifacts == nullptr);

    auto store = shared_store();
    auto resolved = resolve_process_worker_runtime(resolve_options(temp, &store));
    REQUIRE(resolved.ok());
    REQUIRE(resolved.value().entry.install_root == install_root);
    REQUIRE(resolved.value().spec.pool_key.plugin_id == "openocean.example.core_chain");
    REQUIRE(resolved.value().spec.worker.shared_artifacts == nullptr);
    REQUIRE(resolved.value().spec.snapshot_attributes.count("stable_abi.interface_hash") == 1);

    auto registry =
        nlohmann::ordered_json::parse(read_text(temp.path / "plugin_store" / "registry.json"));
    registry["packages"][0]["abi_version"] = "abi-mismatch";
    write_text(temp.path / "plugin_store" / "registry.json", registry.dump(2));
    auto mismatch = resolve_process_worker_runtime(resolve_options(temp, &store));
    REQUIRE(mismatch.is_error());
    REQUIRE(mismatch.status().code() == ErrorCode::kPluginVersionMismatch);
}

TEST_CASE("RuntimeResolver: product runtime rejects legacy worker protocols",
          "[unit][plugin][runtime_resolver][protocol][defensive]") {
    TempRoot temp;
    install_legacy_process_package(temp);
    auto store = shared_store();

    const auto resolved = resolve_process_worker_runtime(resolve_options(temp, &store));
    REQUIRE(resolved.is_error());
    REQUIRE(resolved.status().code() == ErrorCode::kPluginVersionMismatch);
    REQUIRE(resolved.status().field_path() == "stubs/process[].protocol");
}

TEST_CASE("RuntimeResolver: sample graph and payload loading reject malformed artifacts",
          "[unit][plugin][runtime_resolver][defensive]") {
    TempRoot temp;
    const auto install_root = install_process_package(temp);

    auto graph = load_installed_sample_graph(temp.path / "plugin_store",
                                             "openocean.example.core_chain", "1.0.0");
    REQUIRE(graph.ok());
    REQUIRE(graph.value().id == "openocean.example.core_chain.sdk.sample");

    auto payload = load_installed_sample_payload(temp.path / "plugin_store",
                                                 "openocean.example.core_chain", "1.0.0");
    REQUIRE(payload.ok());

    write_text(install_root / "samples" / "graph.json", "[]");
    REQUIRE(load_installed_sample_graph(temp.path / "plugin_store", "openocean.example.core_chain",
                                        "1.0.0")
                .is_error());

    write_text(install_root / "samples" / "input.json", "[]");
    REQUIRE(load_installed_sample_payload(temp.path / "plugin_store",
                                          "openocean.example.core_chain", "1.0.0")
                .is_error());
}

TEST_CASE("RuntimeResolver: graph runtime patch covers success and structural failures",
          "[unit][plugin][runtime_resolver][defensive]") {
    TempRoot temp;
    install_process_package(temp);
    auto store = shared_store();
    auto resolved = resolve_process_worker_runtime(resolve_options(temp, &store));
    REQUIRE(resolved.ok());

    blueprint::Graph empty_id;
    REQUIRE_FALSE(patch_graph_node_for_runtime(empty_id, resolved.value().package.manifest,
                                               resolved.value().spec)
                      .ok());

    blueprint::Graph empty_graph;
    empty_graph.id = "empty";
    REQUIRE_FALSE(patch_graph_node_for_runtime(empty_graph, resolved.value().package.manifest,
                                               resolved.value().spec)
                      .ok());

    auto bad_manifest = resolved.value().package.manifest;
    bad_manifest.nodes.clear();
    blueprint::Graph graph_with_node;
    graph_with_node.id = "graph";
    blueprint::Node node;
    node.id = "sample_node";
    REQUIRE(graph_with_node.add_node(node));
    REQUIRE_FALSE(patch_graph_node_for_runtime(graph_with_node, bad_manifest, resolved.value().spec,
                                               "sample_node")
                      .ok());

    blueprint::Graph unmatched;
    unmatched.id = "unmatched";
    blueprint::Node unrelated;
    unrelated.id = "other";
    unrelated.manifest_node_id = "Other";
    unrelated.plugin_id = "other.plugin";
    REQUIRE(unmatched.add_node(unrelated));
    REQUIRE_FALSE(patch_graph_node_for_runtime(unmatched, resolved.value().package.manifest,
                                               resolved.value().spec, "sample_node")
                      .ok());

    REQUIRE(patch_graph_node_for_runtime(graph_with_node, resolved.value().package.manifest,
                                         resolved.value().spec, "sample_node")
                .ok());
    REQUIRE(graph_with_node.nodes.front().plugin_id == "openocean.example.core_chain");
    REQUIRE(graph_with_node.nodes.front().inputs.size() == 1);
    REQUIRE(graph_with_node.nodes.front().outputs.size() == 1);
    REQUIRE(graph_with_node.nodes.front().adapter_id ==
            protocol_worker_effective_cache_identity(resolved.value().spec.pool_key));
}

TEST_CASE("RuntimeResolver: installed composite package resolves immutable blueprint facts",
          "[unit][plugin][runtime_resolver][composite]") {
    TempRoot temp;
    const auto asset_id = project::AssetId::parse("11111111-1111-4111-8111-111111111111");
    REQUIRE(asset_id.ok());
    blueprint::Graph graph;
    graph.id = "composite.resolver";
    blueprint::Pin entry_pin;
    entry_pin.id = "internal_input";
    entry_pin.direction = blueprint::PinDirection::kOutput;
    entry_pin.kind = blueprint::PinKind::kData;
    entry_pin.schema_id = std::string(kArithmeticRequestSchemaId);
    entry_pin.type_id = std::string(kArithmeticRequestTypeId);
    blueprint::Node entry_node;
    entry_node.id = "entry";
    entry_node.manifest_node_id = "Builtin.Language";
    entry_node.language.kind = blueprint::LanguageNodeKind::kEntry;
    entry_node.outputs.push_back(entry_pin);
    REQUIRE(graph.add_node(entry_node));

    blueprint::Pin return_pin = entry_pin;
    return_pin.id = "internal_output";
    return_pin.direction = blueprint::PinDirection::kInput;
    blueprint::Node return_node;
    return_node.id = "return";
    return_node.manifest_node_id = "Builtin.Language";
    return_node.language.kind = blueprint::LanguageNodeKind::kReturn;
    return_node.inputs.push_back(return_pin);
    REQUIRE(graph.add_node(return_node));

    blueprint::Edge pass;
    pass.id = "pass";
    pass.from_node_id = "entry";
    pass.from_pin_id = "internal_input";
    pass.to_node_id = "return";
    pass.to_pin_id = "internal_output";
    pass.kind = blueprint::EdgeKind::kData;
    REQUIRE(graph.add_edge(pass));
    auto document = blueprint::BlueprintDocument::from_graph(std::move(graph));
    REQUIRE(document.ok());
    project::BlueprintAsset asset;
    asset.asset_id = asset_id.value();
    asset.asset_type = "function_blueprint";
    asset.display_name = "Resolver Composite";
    asset.document = document.value();
    asset.language.callable.kind = blueprint::CallableKind::kProcedure;
    asset.language.callable.signature_id = "resolver.composite";
    const auto asset_status = asset.validate();
    INFO(asset_status.message());
    REQUIRE(asset_status.ok());
    write_text(temp.path / "assets" / "resolver.oobp.json", asset.to_json());
    auto execution_digest = asset.document.compute_execution_digest();
    REQUIRE(execution_digest.ok());

    PluginPackageSpec spec;
    spec.format = std::string(kPluginPackageSpecV2Format);
    spec.plugin = build_arithmetic_example_plugin_package();
    spec.plugin.spec.plugin_id = "openocean.composite.resolver";
    spec.plugin.spec.name = "Resolver Composite";
    spec.nodes.push_back(PackageNodeContract{std::string(kArithmeticExampleNodeId),
                                             PluginNodeRole::kAlgorithm, std::nullopt,
                                             PluginNodeActivationMode::kExecAction});
    spec.execution.kind = PackageExecutionKind::kBlueprintProgram;
    spec.execution.composite = CompositeProgramSpec{
        .root_asset_path = "assets/resolver.oobp.json",
        .root_asset_id = asset.asset_id.value(),
        .content_digest = asset.document.content_digest,
        .execution_digest = execution_digest.value(),
        .max_call_depth = 64,
        .assets = {},
        .public_bindings =
            {
                {.public_pin_id = "input",
                 .direction = CompositePortDirection::kInput,
                 .kind = CompositePortKind::kData,
                 .schema_id = std::string(kArithmeticRequestSchemaId),
                 .type_id = std::string(kArithmeticRequestTypeId),
                 .internal_asset_id = asset.asset_id.value(),
                 .internal_node_id = "entry",
                 .internal_pin_id = "internal_input",
                 .field_path = ""},
                {.public_pin_id = "output",
                 .direction = CompositePortDirection::kOutput,
                 .kind = CompositePortKind::kData,
                 .schema_id = std::string(kArithmeticRequestSchemaId),
                 .type_id = std::string(kArithmeticRequestTypeId),
                 .internal_asset_id = asset.asset_id.value(),
                 .internal_node_id = "return",
                 .internal_pin_id = "internal_output",
                 .field_path = ""},
            },
        .dependencies = {},
    };

    CompositeApkgBuildOptions build_options;
    build_options.authoring_root = temp.path;
    auto archive = build_composite_apkg_archive(spec, temp.path / "resolver.apkg", build_options);
    REQUIRE(archive.ok());
    PluginInstallOptions install_options;
    install_options.plugin_store_root = temp.path / "plugin_store";
    auto installed = install_apkg_package(archive.value().package_root, install_options);
    REQUIRE(installed.ok());

    RuntimeResolveOptions options;
    options.plugin_store_root = install_options.plugin_store_root;
    options.plugin_id = spec.plugin.spec.plugin_id;
    options.plugin_version = spec.plugin.spec.version;
    auto resolved = resolve_composite_package(options);
    INFO((resolved.is_error() ? resolved.status().message() : std::string{}));
    REQUIRE(resolved.ok());
    REQUIRE(resolved.value().root_asset.asset_id.value() == asset.asset_id.value());
    REQUIRE(resolved.value().root_asset.document.content_digest == asset.document.content_digest);
    REQUIRE(resolved.value().package_spec.execution.kind ==
            PackageExecutionKind::kBlueprintProgram);
    REQUIRE(resolved.value().dependencies.empty());

    auto compile_options = relaxed_runtime_compile_options("composite-test");
    auto callable = compile_composite_callable(resolved.value(), {}, compile_options);
    INFO((callable.is_error() ? callable.status().message() : std::string{}));
    REQUIRE(callable.ok());
    REQUIRE(callable.value().public_bindings.size() == 2);
    compiler::LanguageProgram program;
    program.root_asset_id = asset.asset_id.value();
    program.digest = archive.value().package_digest;
    program.callables.push_back(callable.value());
    runtime::NodeExecutorRegistry executors;
    runtime::LanguageStateStore state;
    runtime::RunContext context("composite-resolver", "composite");
    runtime::BlueprintLanguageRuntime language(program, executors, nullptr, state);
    const runtime::RunContext::DataPayload payload{'{', '}', '\n'};
    auto invoked =
        language.invoke(asset.asset_id.value(), "root/composite", {{"input", payload}}, context);
    REQUIRE(invoked.ok());
    REQUIRE(invoked.value().outputs.at("output") == payload);
}

TEST_CASE("RuntimeResolver: composite package compiles its complete Blueprint asset closure",
          "[unit][plugin][runtime_resolver][composite][language]") {
    TempRoot temp;
    const auto make_asset = [](std::string_view asset_id, std::string_view name) {
        project::BlueprintAsset value;
        value.asset_id = project::AssetId::parse(asset_id).value();
        value.asset_type = "function_blueprint";
        value.display_name = std::string(name);
        value.language.callable.kind = blueprint::CallableKind::kProcedure;
        value.language.callable.signature_id = std::string(name);
        blueprint::Graph graph;
        graph.id = std::string(name);
        for (const auto& [node_id, kind] :
             {std::pair{"entry", blueprint::LanguageNodeKind::kEntry},
              std::pair{"return", blueprint::LanguageNodeKind::kReturn}}) {
            blueprint::Node node;
            node.id = node_id;
            node.manifest_node_id = "Builtin.Language";
            node.language.kind = kind;
            REQUIRE(graph.add_node(std::move(node)));
        }
        auto document = blueprint::BlueprintDocument::from_graph(std::move(graph));
        REQUIRE(document.ok());
        value.document = std::move(document).value();
        return value;
    };

    auto root = make_asset("aaaaaaaa-aaaa-4aaa-8aaa-aaaaaaaaaaaa", "root");
    auto helper = make_asset("bbbbbbbb-bbbb-4bbb-8bbb-bbbbbbbbbbbb", "helper");
    blueprint::Node call;
    call.id = "call.helper";
    call.manifest_node_id = "Builtin.Language";
    call.language.kind = blueprint::LanguageNodeKind::kCall;
    call.language.target_asset_id = helper.asset_id.value();
    REQUIRE(root.document.graph.add_node(std::move(call)));
    root.dependencies.push_back({helper.asset_id, std::string("function_blueprint"), std::nullopt});
    REQUIRE(root.document.refresh_content_digest().ok());

    write_text(temp.path / "assets" / "root.oobp.json", root.to_json());
    write_text(temp.path / "assets" / "helper.oobp.json", helper.to_json());
    auto root_execution = root.document.compute_execution_digest();
    auto helper_execution = helper.document.compute_execution_digest();
    REQUIRE(root_execution.ok());
    REQUIRE(helper_execution.ok());

    PluginPackageSpec spec;
    spec.format = std::string(kPluginPackageSpecV2Format);
    spec.plugin = build_arithmetic_example_plugin_package();
    spec.plugin.spec.plugin_id = "openocean.composite.asset-closure";
    spec.plugin.spec.name = "Asset Closure Composite";
    spec.nodes.push_back(PackageNodeContract{std::string(kArithmeticExampleNodeId),
                                             PluginNodeRole::kAlgorithm, std::nullopt,
                                             PluginNodeActivationMode::kExecAction});
    spec.execution.kind = PackageExecutionKind::kBlueprintProgram;
    spec.execution.composite = CompositeProgramSpec{
        .root_asset_path = "assets/root.oobp.json",
        .root_asset_id = root.asset_id.value(),
        .content_digest = root.document.content_digest,
        .execution_digest = root_execution.value(),
        .max_call_depth = 64,
        .assets =
            {
                {"assets/root.oobp.json", root.asset_id.value(), root.asset_type,
                 root.document.content_digest, root_execution.value()},
                {"assets/helper.oobp.json", helper.asset_id.value(), helper.asset_type,
                 helper.document.content_digest, helper_execution.value()},
            },
        .public_bindings = {},
        .dependencies = {},
    };

    CompositeApkgBuildOptions build_options;
    build_options.authoring_root = temp.path;
    auto archive =
        build_composite_apkg_archive(spec, temp.path / "asset-closure.apkg", build_options);
    INFO((archive.is_error() ? archive.status().message() : std::string{}));
    REQUIRE(archive.ok());
    PluginInstallOptions install_options;
    install_options.plugin_store_root = temp.path / "plugin_store";
    REQUIRE(install_apkg_package(archive.value().package_root, install_options).ok());

    RuntimeResolveOptions resolve_options;
    resolve_options.plugin_store_root = install_options.plugin_store_root;
    resolve_options.plugin_id = spec.plugin.spec.plugin_id;
    resolve_options.plugin_version = spec.plugin.spec.version;
    auto resolved = resolve_composite_package(resolve_options);
    INFO((resolved.is_error() ? resolved.status().message() : std::string{}));
    REQUIRE(resolved.ok());
    REQUIRE(resolved.value().assets.size() == 2);
    auto program = compile_composite_program(resolved.value(), {},
                                             relaxed_runtime_compile_options("asset-closure"));
    INFO((program.is_error() ? program.status().message() : std::string{}));
    REQUIRE(program.ok());
    REQUIRE(program.value().callables.size() == 2);
    REQUIRE(program.value().call_sites.size() == 1);
    CHECK(program.value().call_sites.front().target_asset_id == helper.asset_id.value());

    SECTION("one preparation reuses an immutable definition without charging twice") {
        auto options = relaxed_runtime_compile_options("asset-closure");
        options.max_nodes = root.document.graph.nodes.size() + helper.document.graph.nodes.size();
        CompositeCompilationSession session({}, options);
        auto first = session.compile(resolved.value());
        REQUIRE(first.ok());
        auto second = session.compile(resolved.value());
        REQUIRE(second.ok());
        CHECK(first.value().get() == second.value().get());
        CHECK(first.value()->digest == program.value().digest);
    }
    SECTION("closure budget is shared across calls in one preparation") {
        auto options = relaxed_runtime_compile_options("asset-closure");
        options.max_nodes = root.document.graph.nodes.size() + helper.document.graph.nodes.size();
        CompositeCompilationSession session({}, options);
        REQUIRE(session.compile(resolved.value()).ok());
        auto another = resolved.value();
        // A second exact package identity consumes a separate definition budget,
        // even when its individual asset set would fit a per-package limit.
        another.entry.plugin_id = "other.exact.package";
        auto rejected = session.compile(another);
        REQUIRE_FALSE(rejected.ok());
        CHECK(rejected.status().code() == ErrorCode::kResourceExhausted);
        CHECK_FALSE(session.compile(resolved.value()).ok());
    }
    SECTION("cached definitions still honor cancellation") {
        auto options = relaxed_runtime_compile_options("asset-closure");
        concurrency::CancellationTokenSource cancellation;
        options.cancellation = cancellation.token();
        CompositeCompilationSession session({}, options);
        REQUIRE(session.compile(resolved.value()).ok());
        cancellation.cancel();
        auto rejected = session.compile(resolved.value());
        REQUIRE_FALSE(rejected.ok());
        CHECK(rejected.status().code() == ErrorCode::kCancelled);
    }
    SECTION("an expired shared deadline rejects compilation before graph work") {
        auto options = relaxed_runtime_compile_options("asset-closure");
        options.analysis_deadline = std::chrono::steady_clock::now() - std::chrono::seconds(1);
        CompositeCompilationSession session({}, options);
        auto rejected = session.compile(resolved.value());
        REQUIRE_FALSE(rejected.ok());
        CHECK(rejected.status().code() == ErrorCode::kTimeout);
    }
}

TEST_CASE("Packaged Python runtime patches one exact node without rewriting object pins",
          "[unit][plugin][python][contract]") {
    ResolvedPythonRuntime resolved;
    resolved.entry.plugin_id = "domain.provider";
    resolved.entry.plugin_version = "1.0.0";
    resolved.entry.abi_version = "domain-v1";
    resolved.manifest_node_id = "Provider";
    resolved.spec.cache_identity = "package:fixed-generation";
    NodeManifest declaration;
    declaration.id = "Provider";
    resolved.package.manifest.nodes.push_back(declaration);
    blueprint::Graph graph;
    graph.id = "python-runtime-patch";
    blueprint::Node node;
    node.id = "selected";
    node.plugin_id = resolved.entry.plugin_id;
    node.plugin_version = resolved.entry.plugin_version;
    node.manifest_node_id = resolved.manifest_node_id;
    blueprint::Pin input;
    input.id = "ocean_environment";
    input.schema_id = "marine.water";
    input.type_id = "marine.water.payload";
    input.direction = blueprint::PinDirection::kInput;
    node.inputs.push_back(input);
    auto output = input;
    output.id = "public_view";
    output.direction = blueprint::PinDirection::kOutput;
    node.outputs.push_back(output);
    graph.nodes.push_back(node);
    node.id = "other-instance";
    node.manifest_node_id = "OtherProvider";
    graph.nodes.push_back(node);
    REQUIRE(patch_graph_node_for_python_runtime(graph, resolved, "selected").ok());
    CHECK(graph.nodes.front().inputs == std::vector<blueprint::Pin>{input});
    CHECK(graph.nodes.front().outputs == std::vector<blueprint::Pin>{output});
    CHECK(graph.nodes.back() == node);
    const auto before = graph.to_json();
    CHECK_FALSE(patch_graph_node_for_python_runtime(graph, resolved, "other-instance").ok());
    CHECK_FALSE(patch_graph_node_for_python_runtime(graph, resolved, "missing").ok());
    CHECK(graph.to_json() == before);
    compiler::PlanNode planned;
    planned.plugin_id = resolved.entry.plugin_id;
    planned.plugin_version = "2.0.0";
    planned.manifest_node_id = resolved.manifest_node_id;
    CHECK_FALSE(patch_plan_node_for_python_runtime(planned, resolved).ok());
    planned.plugin_version = resolved.entry.plugin_version;
    REQUIRE(patch_plan_node_for_python_runtime(planned, resolved).ok());
    CHECK(planned.adapter_id == resolved.spec.cache_identity);
    CHECK(planned.adapter_version == python::kPythonProtocolVersion);
    RuntimeResolveOptions empty;
    CHECK_FALSE(resolve_python_worker_runtime(empty, "Provider").ok());
}
