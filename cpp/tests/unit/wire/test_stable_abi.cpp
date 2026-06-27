#include "openocean/wire/stable_abi.hpp"

#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>

#include <cmath>
#include <limits>
#include <string>
#include <vector>

using namespace openocean;
using namespace openocean::wire;

namespace {

contracts::FieldSchema field(std::string id,
                             contracts::PayloadValueType type,
                             bool required) {
    contracts::FieldSchema out;
    out.id = std::move(id);
    out.type = type;
    out.required = required;
    return out;
}

contracts::PayloadSchema stable_schema() {
    contracts::PayloadSchema schema;
    schema.schema_id = "openocean.test.stable.v1";
    schema.schema_version = "1";
    schema.fields = {
        field("name", contracts::PayloadValueType::kString, true),
        field("gain", contracts::PayloadValueType::kFloat64, true),
        field("count", contracts::PayloadValueType::kInt64, true),
        field("enabled", contracts::PayloadValueType::kBool, true),
        field("meta", contracts::PayloadValueType::kJson, false),
        field("samples", contracts::PayloadValueType::kArrayFloat64, true),
    };
    return schema;
}

artifact::ArtifactDescriptor descriptor() {
    artifact::ArtifactDescriptor out;
    out.artifact.artifact_id = "pressure";
    out.artifact.producer_node_id = "bellhop";
    out.artifact.producer_plugin_id = "openocean.test.bellhop";
    out.artifact.producer_plugin_version = "1.0.0";
    out.artifact.schema_id = "openocean.test.artifact.v1";
    out.artifact.schema_version = "1";
    out.artifact.role = contracts::SonarRole::kPropagation;
    out.artifact.artifact_uri = "shared_memory://Local/OpenOcean_test";
    out.artifact.digest = "sha256:test";
    out.artifact.size_bytes = 32;
    out.artifact.media_type = "application/octet-stream";
    out.transport.kind = artifact::ArtifactTransportKind::kSharedMemory;
    out.transport.root_id = "openocean.shared";
    out.transport.attributes["shared_name"] = "Local\\OpenOcean_test";
    out.transport.attributes["bytes"] = "32";
    return out;
}

}  // namespace

TEST_CASE("Stable ABI: binary payload round-trips supported field types",
          "[unit][wire][stable_abi]") {
    const auto schema = stable_schema();
    const auto input = nlohmann::ordered_json{
        {"name", "bellhop"},
        {"gain", 12.5},
        {"count", 42},
        {"enabled", true},
        {"meta", nlohmann::ordered_json{{"run_type", "Ray"}}},
        {"samples", nlohmann::ordered_json::array({1.0, 2.0, 3.5})},
    }.dump();

    auto encoded = encode_json_payload(schema, input);
    REQUIRE(encoded.ok());
    REQUIRE_FALSE(encoded.value().empty());

    auto decoded = decode_json_payload(schema, encoded.value());
    REQUIRE(decoded.ok());
    const auto output = nlohmann::ordered_json::parse(decoded.value());
    REQUIRE(output.at("name") == "bellhop");
    REQUIRE(output.at("gain") == 12.5);
    REQUIRE(output.at("count") == 42);
    REQUIRE(output.at("enabled") == true);
    REQUIRE(output.at("meta").at("run_type") == "Ray");
    REQUIRE(output.at("samples").size() == 3);
}

TEST_CASE("Stable ABI: payload envelope serializes with base64 and digest",
          "[unit][wire][stable_abi][envelope]") {
    const auto schema = stable_schema();
    auto envelope = make_inline_payload_envelope(
        schema,
        "StableRequest",
        R"json({"name":"x","gain":1.25,"count":7,"enabled":false,"samples":[4.0]})json");
    REQUIRE(envelope.ok());
    REQUIRE(envelope.value().encoding == kStablePayloadEncoding);
    REQUIRE(envelope.value().interface_hash == interface_hash_for_schema(schema));
    REQUIRE(envelope.value().payload_digest ==
            payload_digest_for_bytes(envelope.value().inline_payload));

    const auto text = payload_envelope_to_json(envelope.value());
    REQUIRE(text.find("inline_base64") != std::string::npos);
    auto parsed = payload_envelope_from_json(text);
    REQUIRE(parsed.ok());
    REQUIRE(parsed.value().payload_digest == envelope.value().payload_digest);
    auto decoded = decode_json_payload(schema, parsed.value().inline_payload);
    REQUIRE(decoded.ok());
}

TEST_CASE("Stable ABI: artifact_ref is encoded as ArtifactDescriptor JSON",
          "[unit][wire][stable_abi][artifact]") {
    contracts::PayloadSchema schema;
    schema.schema_id = "openocean.test.artifact_payload.v1";
    schema.schema_version = "1";
    schema.fields = {field("artifact", contracts::PayloadValueType::kArtifactRef, true)};

    const auto artifact_json = nlohmann::ordered_json::parse(
        artifact::artifact_descriptor_to_json(descriptor()));
    const auto input = nlohmann::ordered_json{{"artifact", artifact_json}}.dump();
    auto encoded = encode_json_payload(schema, input);
    REQUIRE(encoded.ok());
    auto decoded = decode_json_payload(schema, encoded.value());
    REQUIRE(decoded.ok());
    const auto output = nlohmann::ordered_json::parse(decoded.value());
    REQUIRE(output.at("artifact").at("kind") == artifact::kArtifactDescriptorKind);
}

TEST_CASE("Stable ABI: defensive decoder rejects corrupt inputs",
          "[unit][wire][stable_abi][defensive]") {
    BinaryWriter writer;
    writer.bool_value(true);
    auto bytes = writer.take();
    bytes.push_back(0xff);
    BinaryReader reader(bytes);
    REQUIRE(reader.bool_value().ok());
    REQUIRE_FALSE(reader.require_done().ok());

    BinaryWriter bad_bool_writer;
    bad_bool_writer.u8(2);
    BinaryReader bad_bool_reader(bad_bool_writer.bytes());
    REQUIRE_FALSE(bad_bool_reader.bool_value().ok());

    BinaryWriter nan_writer;
    REQUIRE_FALSE(nan_writer.f64(std::numeric_limits<double>::quiet_NaN()).ok());

    const auto schema = stable_schema();
    REQUIRE_FALSE(encode_json_payload(schema, R"json({"gain":1.0})json").ok());
    REQUIRE_FALSE(encode_json_payload(
        schema,
        R"json({"name":"x","gain":null,"count":1,"enabled":true,"samples":[]})json")
                      .ok());
    REQUIRE_FALSE(base64_decode("bad").ok());
}

TEST_CASE("Stable ABI: interface hash changes with schema facts",
          "[unit][wire][stable_abi][hash]") {
    auto a = stable_schema();
    auto b = stable_schema();
    REQUIRE(interface_hash_for_schema(a) == interface_hash_for_schema(b));
    b.fields[1].id = "gain_db";
    REQUIRE(interface_hash_for_schema(a) != interface_hash_for_schema(b));
    b = stable_schema();
    std::swap(b.fields[0], b.fields[1]);
    REQUIRE(interface_hash_for_schema(a) != interface_hash_for_schema(b));
}
