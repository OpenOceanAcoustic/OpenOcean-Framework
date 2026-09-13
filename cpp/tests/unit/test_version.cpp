#include "openocean/version.hpp"

#include <catch2/catch_test_macros.hpp>

#include <string>

using namespace openocean;

TEST_CASE("Version defaults to the library baseline", "[version]") {
    Version v;
    REQUIRE(v.major == 0);
    REQUIRE(v.minor == 1);
    REQUIRE(v.patch == 0);
}

TEST_CASE("Version formats as semantic version text", "[version]") {
    Version v{1, 2, 3};
    REQUIRE(v.to_string() == "1.2.3");
}

TEST_CASE("Version equality compares all fields", "[version]") {
    Version a{1, 0, 0};
    Version b{1, 0, 0};
    Version c{2, 0, 0};
    REQUIRE(a == b);
    REQUIRE(a != c);
}

TEST_CASE("Version ordering follows major minor patch", "[version]") {
    Version v1{1, 0, 0};
    Version v2{1, 1, 0};
    Version v3{2, 0, 0};

    REQUIRE(v1 < v2);
    REQUIRE(v2 < v3);
    REQUIRE(v1 < v3);
}

TEST_CASE("library_version returns the current baseline", "[version]") {
    Version v = library_version();
    REQUIRE(v == Version{0, 0, 1});
}

TEST_CASE("product build facts expose the canonical alpha release identity", "[version][release]") {
    const auto facts = product_build_facts();
    REQUIRE(facts.product_version == "0.0.2-alpha.1");
    REQUIRE_FALSE(facts.source_commit.empty());
    REQUIRE_FALSE(facts.build_type.empty());
    REQUIRE_FALSE(facts.target_arch.empty());
}

TEST_CASE("BuildInfo exposes non-empty build metadata", "[version]") {
    BuildInfo info = build_info();
    REQUIRE_FALSE(info.compiler.empty());
    REQUIRE_FALSE(info.compiler_version.empty());
    REQUIRE_FALSE(info.build_type.empty());
    REQUIRE_FALSE(info.build_time.empty());
}

TEST_CASE("BuildInfo formats a readable summary", "[version]") {
    std::string s = build_info().to_string();
    REQUIRE_FALSE(s.empty());
    REQUIRE(s.find("OpenOcean") != std::string::npos);
}
