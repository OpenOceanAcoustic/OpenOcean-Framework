#include "openocean/plugin/hot_reload.hpp"

#include <catch2/catch_test_macros.hpp>

using namespace openocean;
using namespace openocean::plugin;

namespace {

PluginManifest manifest(std::string version) {
    NodeManifest node;
    node.id = "Adder";
    node.display_name = "Adder";
    node.domain_role = core::DomainRole::kDataSource;
    node.output_schemas = {"math.sum"};
    node.input_modes = {InputMode::kMemory};
    node.streaming_modes = {StreamingMode::kNone};

    PluginManifest manifest;
    manifest.plugin_id = "openocean.test.math";
    manifest.name = "Math";
    manifest.version = std::move(version);
    manifest.abi_version = "m19";
    manifest.nodes.push_back(std::move(node));
    return manifest;
}

}  // namespace

TEST_CASE("M19 PluginManifestRegistry: distinguishes multiple versions of one plugin",
          "[unit][plugin][m19]") {
    PluginManifestRegistry registry;
    REQUIRE(registry.register_manifest(manifest("1.0.0")).ok());
    REQUIRE(registry.register_manifest(manifest("1.1.0")).ok());

    REQUIRE(registry.size() == 2);
    REQUIRE(registry.find_manifest("openocean.test.math", "1.0.0") != nullptr);
    REQUIRE(registry.find_manifest("openocean.test.math", "1.1.0") != nullptr);
    REQUIRE(registry.find_latest_manifest("openocean.test.math")->version == "1.1.0");
    REQUIRE(registry.find_node("openocean.test.math", "1.0.0", "Adder") != nullptr);

    auto duplicate = registry.register_manifest(manifest("1.1.0"));
    REQUIRE_FALSE(duplicate.ok());
}

TEST_CASE("M19 HotReloadManager: restart-safe generation swap preserves old leases",
          "[unit][plugin][m19][defensive]") {
    HotReloadManager manager;

    auto first_install = manager.install_generation({manifest("1.0.0")});
    REQUIRE(first_install.ok());
    auto old_generation = manager.acquire_generation();
    REQUIRE(old_generation->generation == 1);
    REQUIRE(old_generation->find_manifest("openocean.test.math", "1.0.0") != nullptr);

    auto second_install = manager.install_generation({manifest("1.1.0")});
    REQUIRE(second_install.ok());
    auto new_generation = manager.acquire_generation();
    REQUIRE(new_generation->generation == 2);
    REQUIRE(new_generation->find_manifest("openocean.test.math", "1.1.0") != nullptr);

    REQUIRE(old_generation->generation == 1);
    REQUIRE(old_generation->find_manifest("openocean.test.math", "1.0.0") != nullptr);
    REQUIRE(old_generation->find_manifest("openocean.test.math", "1.1.0") == nullptr);

    const auto events = manager.events();
    REQUIRE(events.size() == 2);
    REQUIRE(events.back().previous_generation == 1);
    REQUIRE(events.back().new_generation == 2);
}

TEST_CASE("M19 HotReloadManager: rejects invalid generations",
          "[unit][plugin][m19][defensive]") {
    HotReloadManager manager;
    REQUIRE(to_string(ReloadPolicy::kRestartSafe) == "restart_safe");
    REQUIRE(to_string(static_cast<ReloadPolicy>(99)) == "restart_safe");

    auto bad_policy = manager.install_generation({manifest("1.0.0")},
                                                 static_cast<ReloadPolicy>(99));
    REQUIRE(bad_policy.is_error());

    auto empty = manager.install_generation({});
    REQUIRE(empty.is_error());

    auto bad = manifest("1.0.0");
    bad.abi_version.clear();
    auto invalid = manager.install_generation({bad});
    REQUIRE(invalid.is_error());
    REQUIRE(manager.current_generation() == 0);
}
