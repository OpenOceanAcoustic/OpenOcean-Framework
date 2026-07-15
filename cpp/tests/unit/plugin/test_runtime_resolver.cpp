#include "openocean/plugin/runtime_resolver.hpp"

#include "openocean/plugin/sdk.hpp"

#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <system_error>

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
        package.stubs.descriptors.begin(),
        package.stubs.descriptors.end(),
        [](const auto& item) { return item.target == PluginStubTarget::kProcessWorker; });
    REQUIRE(descriptor != package.stubs.descriptors.end());
    descriptor->protocol = "openocean.process_worker.v2";
    auto body = nlohmann::ordered_json::parse(descriptor->body_json);
    body["protocol"] = descriptor->protocol;
    body["cache_identity_hint"] = "legacy-v2-package";
    descriptor->body_json = body.dump();

    const auto apkg_root = temp.path / "legacy-core-chain.apkg";
    auto built = build_apkg_package(package, apkg_root);
    REQUIRE(built.ok());

    PluginInstallOptions options;
    options.plugin_store_root = temp.path / "plugin_store";
    auto installed = install_apkg_package(apkg_root, options);
    REQUIRE(installed.ok());
    return installed.value().install_root;
}

RuntimeResolveOptions resolve_options(const TempRoot& temp,
                                      artifact::SharedArtifactStore* store) {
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
    REQUIRE(entries.value().size() == 1);
    REQUIRE(entries.value().front().plugin_id == "demo");
    REQUIRE(entries.value().front().install_root == store / "relative/install");
    REQUIRE(entries.value().front().generation == 1);

    REQUIRE(find_installed_plugin(store, "demo").ok());
    REQUIRE(find_installed_plugin(store, "demo", "1.0.0").ok());
    REQUIRE(find_installed_plugin(store, "demo", "2.0.0").is_error());
    REQUIRE(find_installed_plugin(store, "missing").is_error());
}

TEST_CASE("RuntimeResolver: installed package resolves optional data-plane facts and rejects unsafe variants",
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

    auto registry = nlohmann::ordered_json::parse(read_text(temp.path / "plugin_store" /
                                                            "registry.json"));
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
                                             "openocean.example.core_chain",
                                             "1.0.0");
    REQUIRE(graph.ok());
    REQUIRE(graph.value().id == "openocean.example.core_chain.sdk.sample");

    auto payload = load_installed_sample_payload(temp.path / "plugin_store",
                                                 "openocean.example.core_chain",
                                                 "1.0.0");
    REQUIRE(payload.ok());

    write_text(install_root / "samples" / "graph.json", "[]");
    REQUIRE(load_installed_sample_graph(temp.path / "plugin_store",
                                        "openocean.example.core_chain",
                                        "1.0.0").is_error());

    write_text(install_root / "samples" / "input.json", "[]");
    REQUIRE(load_installed_sample_payload(temp.path / "plugin_store",
                                          "openocean.example.core_chain",
                                          "1.0.0").is_error());
}

TEST_CASE("RuntimeResolver: graph runtime patch covers success and structural failures",
          "[unit][plugin][runtime_resolver][defensive]") {
    TempRoot temp;
    install_process_package(temp);
    auto store = shared_store();
    auto resolved = resolve_process_worker_runtime(resolve_options(temp, &store));
    REQUIRE(resolved.ok());

    blueprint::Graph empty_id;
    REQUIRE_FALSE(patch_graph_node_for_runtime(empty_id,
                                               resolved.value().package.manifest,
                                               resolved.value().spec)
                      .ok());

    blueprint::Graph empty_graph;
    empty_graph.id = "empty";
    REQUIRE_FALSE(patch_graph_node_for_runtime(empty_graph,
                                               resolved.value().package.manifest,
                                               resolved.value().spec)
                      .ok());

    auto bad_manifest = resolved.value().package.manifest;
    bad_manifest.nodes.clear();
    blueprint::Graph graph_with_node;
    graph_with_node.id = "graph";
    blueprint::Node node;
    node.id = "sample_node";
    REQUIRE(graph_with_node.add_node(node));
    REQUIRE_FALSE(patch_graph_node_for_runtime(graph_with_node,
                                               bad_manifest,
                                               resolved.value().spec,
                                               "sample_node")
                      .ok());

    blueprint::Graph unmatched;
    unmatched.id = "unmatched";
    blueprint::Node unrelated;
    unrelated.id = "other";
    unrelated.manifest_node_id = "Other";
    unrelated.plugin_id = "other.plugin";
    REQUIRE(unmatched.add_node(unrelated));
    REQUIRE_FALSE(patch_graph_node_for_runtime(unmatched,
                                               resolved.value().package.manifest,
                                               resolved.value().spec,
                                               "sample_node")
                      .ok());

    REQUIRE(patch_graph_node_for_runtime(graph_with_node,
                                         resolved.value().package.manifest,
                                         resolved.value().spec,
                                         "sample_node")
                .ok());
    REQUIRE(graph_with_node.nodes.front().plugin_id == "openocean.example.core_chain");
    REQUIRE(graph_with_node.nodes.front().inputs.size() == 1);
    REQUIRE(graph_with_node.nodes.front().outputs.size() == 1);
    REQUIRE(graph_with_node.nodes.front().adapter_id.find("openocean.example.core_chain") !=
            std::string::npos);
}
