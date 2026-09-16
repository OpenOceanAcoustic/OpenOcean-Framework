#include <catch2/catch_test_macros.hpp>

#include "openocean/plugin/sdk.hpp"

TEST_CASE("Package SDK can construct and serialize a plugin without linking Runtime or Engine",
          "[unit][sdk][boundary]") {
    const auto package = openocean::plugin::build_arithmetic_example_plugin_package();
    REQUIRE(package.ok());
    REQUIRE_FALSE(package.spec.plugin_id.empty());
    REQUIRE_FALSE(package.stubs.descriptors.empty());
}

#include <algorithm>
#include <fstream>
#include <nlohmann/json.hpp>

#include "openocean/plugin/package_catalog.hpp"
#include "openocean/resource/scoped_temp_dir.hpp"

TEST_CASE("Catalog isolates unrelated corruption and runtime rechecks exact dependencies",
          "[unit][sdk][catalog-isolation]") {
    using namespace openocean;
    resource::ScopedTempDir temporary("catalog-isolation-");
    const std::filesystem::path root = temporary.path();
    const auto package = plugin::build_arithmetic_example_plugin_package();
    REQUIRE(package.ok());
    REQUIRE(plugin::build_apkg_package(package, root / "valid.apkg").ok());
    plugin::PluginInstallOptions options;
    options.plugin_store_root = root / "store";
    const auto installed = plugin::install_apkg_package(root / "valid.apkg", options);
    REQUIRE(installed.ok());
    nlohmann::json registry;
    {
        std::ifstream input(options.plugin_store_root / "registry.json");
        input >> registry;
    }
    registry["packages"].push_back({{"plugin_id", "unrelated.bad"},
                                    {"plugin_version", "1.0.0"},
                                    {"package_digest", "bad"},
                                    {"install_root", "missing"}});
    {
        std::ofstream output(options.plugin_store_root / "registry.json");
        output << registry;
    }
    plugin::PackageCatalog catalog(options.plugin_store_root, 128U * 1024U * 1024U);
    auto snapshot = catalog.snapshot();
    REQUIRE(snapshot.ok());
    REQUIRE(snapshot.value()->packages.size() == 1);
    REQUIRE(snapshot.value()->diagnostics.size() == 1);
    REQUIRE(snapshot.value()->diagnostics.front().plugin_id == "unrelated.bad");
    REQUIRE_FALSE(catalog.editor_description("unrelated.bad", "1.0.0").ok());
    auto entries = plugin::list_installed_plugins(options.plugin_store_root);
    REQUIRE(entries.ok());
    auto good =
        std::find_if(entries.value().begin(), entries.value().end(),
                     [&](const auto& entry) { return entry.plugin_id == package.spec.plugin_id; });
    REQUIRE(good != entries.value().end());
    plugin::PackageInspectionSession first(128U * 1024U * 1024U);
    REQUIRE(first.runtime_description(*good).ok());
    {
        std::ofstream corrupt(good->install_root / "manifest.json");
        corrupt << "corrupted";
    }
    // Authoring identity is immutable until explicit refresh; execution never
    // mistakes cached metadata for current executable integrity.
    REQUIRE(catalog.snapshot().value() == snapshot.value());
    plugin::PackageInspectionSession second(128U * 1024U * 1024U);
    REQUIRE_FALSE(second.runtime_description(*good).ok());
    catalog.invalidate();
    auto refreshed = catalog.snapshot();
    REQUIRE(refreshed.ok());
    REQUIRE(refreshed.value()->packages.empty());
    REQUIRE(refreshed.value()->diagnostics.size() == 2);
}
