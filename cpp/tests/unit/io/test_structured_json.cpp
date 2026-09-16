#include <catch2/catch_test_macros.hpp>
#include <fstream>
#include <limits>

#include "openocean/io/json.hpp"
#include "openocean/io/read_text_file.hpp"
#include "openocean/io/yaml.hpp"
#include "openocean/resource/scoped_temp_dir.hpp"
using namespace openocean;
TEST_CASE("Structured JSON enforces budgets and preserves numeric policy",
          "[io][json][structured]") {
    REQUIRE(io::parse_json("{\"value\":1,\"value\":2}").is_error());
    REQUIRE(io::parse_json("{\"v\":1,\"\\u0076\":2}").is_error());
    REQUIRE(io::parse_json("{} trailing").is_error());
    REQUIRE(io::parse_json("18446744073709551616").is_error());
    REQUIRE(io::parse_json("-9223372036854775809").is_error());
    REQUIRE(io::parse_json("1e9999").is_error());
    REQUIRE(io::parse_json("1e-9999").is_error());
    auto maximum = io::parse_json("18446744073709551615");
    REQUIRE(maximum.ok());
    REQUIRE(maximum.value().get<std::uint64_t>() == UINT64_MAX);
    io::JsonParseOptions options;
    options.numeric_policy = io::JsonNumericPolicy::kSignedOnly;
    REQUIRE(io::parse_json("9223372036854775808", options).is_error());
    auto signed_value = io::parse_json("9223372036854775807", options);
    REQUIRE(signed_value.ok());
    REQUIRE(signed_value.value().get<std::int64_t>() == INT64_MAX);
    options.max_bytes = 2;
    REQUIRE(io::parse_json("[1]", options).is_error());
    options = {};
    options.max_depth = 1;
    REQUIRE(io::parse_json("[1]", options).ok());
    REQUIRE(io::parse_json("[[]]", options).is_error());
    options = {};
    options.max_nodes = 2;
    REQUIRE(io::parse_json("[1]", options).ok());
    REQUIRE(io::parse_json("[1,2]", options).is_error());
    REQUIRE(io::parse_json("{\"x\":1}", options).is_error());  // Object keys are budgeted.
    REQUIRE_FALSE(io::validate_json(nlohmann::json(std::numeric_limits<double>::quiet_NaN())).ok());
}
TEST_CASE("YAML quotes tags aliases duplicates and expansion are explicit",
          "[io][yaml][structured]") {
    auto value = io::yaml_to_json(
        "a: 'true'\nb: \"42\"\nc: !!str 1.5\nd: !!float 1\ne: 18446744073709551615\n");
    REQUIRE(value.ok());
    REQUIRE(value.value()["a"] == "true");
    REQUIRE(value.value()["b"] == "42");
    REQUIRE(value.value()["c"] == "1.5");
    REQUIRE(value.value()["d"] == 1.0);
    REQUIRE(value.value()["e"].get<std::uint64_t>() == UINT64_MAX);
    REQUIRE(io::yaml_to_json("a: 1\na: 2\n").is_error());
    REQUIRE(io::yaml_to_json("a: !unknown 1\n").is_error());
    REQUIRE(io::yaml_to_json("a: !!int text\n").is_error());
    REQUIRE(io::yaml_to_json("a: .inf\n").is_error());
    REQUIRE(io::yaml_to_json("a: &cycle [*cycle]\n").is_error());
    REQUIRE(io::yaml_to_json("a: 1\n---\na: 2\n").is_error());
    auto alias = io::yaml_to_json("a: &base [1, 2]\nb: *base\n");
    REQUIRE(alias.ok());
    REQUIRE(alias.value()["a"] == alias.value()["b"]);
    io::JsonParseOptions options;
    options.max_nodes = 12;
    REQUIRE(io::yaml_to_json("a: &base [1,2,3]\nb: [*base,*base,*base]\n", options).is_error());
    options = {};
    options.max_depth = 2;
    REQUIRE(io::yaml_to_json("a: [[[]]]", options).is_error());
    const nlohmann::json original{
        {"bool_text", "true"}, {"number_text", "1"}, {"maximum", UINT64_MAX}};
    auto yaml = io::json_to_yaml(original);
    REQUIRE(yaml.ok());
    auto roundtrip = io::yaml_to_json(yaml.value());
    REQUIRE(roundtrip.ok());
    REQUIRE(roundtrip.value() == original);
}

TEST_CASE("Bounded text reader rejects the byte after its exact limit", "[foundation][io]") {
    resource::ScopedTempDir root("bounded-reader-");
    const auto path = std::filesystem::path(root.path()) / "input.json";
    {
        std::ofstream out(path, std::ios::binary);
        out << "12345";
    }
    REQUIRE_FALSE(openocean::io::read_text_file_bounded(path, 0).ok());
    REQUIRE_FALSE(openocean::io::read_text_file_bounded(path, 4).ok());
    REQUIRE(openocean::io::read_text_file_bounded(path, 5).value() == "12345");
    REQUIRE(openocean::io::read_text_file_bounded(path, 6).value() == "12345");
    std::filesystem::remove(path);
}

TEST_CASE("Bounded reader distinguishes an absent file from an IO failure",
          "[foundation][performance]") {
    resource::ScopedTempDir root("bounded-reader-");
    const auto missing =
        io::read_text_file_bounded(std::filesystem::path(root.path()) / "absent.json");
    REQUIRE_FALSE(missing.ok());
    REQUIRE(missing.status().code() == ErrorCode::kFileNotFound);
    const auto directory = io::read_text_file_bounded(root.path());
    REQUIRE_FALSE(directory.ok());
    REQUIRE(directory.status().code() == ErrorCode::kIoError);
}
