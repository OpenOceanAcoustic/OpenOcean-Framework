#include "openocean/wire/stable_abi.hpp"

#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>

#include <cmath>
#include <cstdint>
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
    out.artifact.artifact_id = "result";
    out.artifact.producer_node_id = "compute";
    out.artifact.producer_plugin_id = "openocean.test.compute";
    out.artifact.producer_plugin_version = "1.0.0";
    out.artifact.schema_id = "openocean.test.artifact.v1";
    out.artifact.schema_version = "1";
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
        {"name", "compute"},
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
    REQUIRE(output.at("name") == "compute");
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

TEST_CASE("Stable ABI: binary primitives use little-endian checked reads",
          "[unit][wire][stable_abi]") {
    BinaryWriter writer;
    writer.u8(0xab);
    writer.u32(0x11223344U);
    writer.u64(0x0102030405060708ULL);
    writer.i64(-7);
    REQUIRE(writer.f64(3.25).ok());
    REQUIRE(writer.bytes_value(std::vector<std::uint8_t>{1, 2, 3}).ok());
    REQUIRE(writer.string_value("hello").ok());

    BinaryReader reader(writer.bytes());
    REQUIRE(reader.remaining() == writer.bytes().size());
    REQUIRE(reader.u8().value() == 0xab);
    REQUIRE(reader.u32().value() == 0x11223344U);
    REQUIRE(reader.u64().value() == 0x0102030405060708ULL);
    REQUIRE(reader.i64().value() == -7);
    REQUIRE(reader.f64().value() == 3.25);
    REQUIRE(reader.bytes_value(3).value() == std::vector<std::uint8_t>{1, 2, 3});
    REQUIRE(reader.string_value(5).value() == "hello");
    REQUIRE(reader.done());
}

TEST_CASE("Stable ABI: reader and writer enforce limits and null safety",
          "[unit][wire][stable_abi][defensive]") {
    std::uint8_t byte = 0;
    BinaryReader null_reader(nullptr, 1);
    REQUIRE_FALSE(null_reader.u8().ok());

    BinaryReader truncated(&byte, 1);
    REQUIRE_FALSE(truncated.u32().ok());

    BinaryWriter raw_writer;
    REQUIRE_FALSE(raw_writer.raw(nullptr, 1).ok());
    REQUIRE(raw_writer.raw(nullptr, 0).ok());

    BinaryWriter string_writer;
    REQUIRE(string_writer.string_value(std::string("a\0b", 3)).ok());
    BinaryReader string_reader(string_writer.bytes());
    REQUIRE_FALSE(string_reader.string_value(8).ok());

    BinaryWriter bytes_writer;
    REQUIRE(bytes_writer.bytes_value(std::vector<std::uint8_t>{1, 2, 3}).ok());
    BinaryReader bytes_reader(bytes_writer.bytes());
    REQUIRE_FALSE(bytes_reader.bytes_value(2).ok());
}

TEST_CASE("Stable ABI: encoder rejects type and resource limit violations",
          "[unit][wire][stable_abi][defensive]") {
    auto schema = stable_schema();

    REQUIRE_FALSE(encode_json_payload(schema, "[]").ok());
    REQUIRE_FALSE(encode_json_payload(
        schema,
        R"json({"name":1,"gain":1.0,"count":1,"enabled":true,"samples":[]})json")
                      .ok());
    REQUIRE_FALSE(encode_json_payload(
        schema,
        R"json({"name":"x","gain":"bad","count":1,"enabled":true,"samples":[]})json")
                      .ok());
    REQUIRE_FALSE(encode_json_payload(
        schema,
        R"json({"name":"x","gain":1.0,"count":1.5,"enabled":true,"samples":[]})json")
                      .ok());
    REQUIRE_FALSE(encode_json_payload(
        schema,
        R"json({"name":"x","gain":1.0,"count":1,"enabled":"true","samples":[]})json")
                      .ok());
    REQUIRE_FALSE(encode_json_payload(
        schema,
        R"json({"name":"x","gain":1.0,"count":1,"enabled":true,"samples":[1,"bad"]})json")
                      .ok());

    BinaryCodecLimits limits;
    limits.max_string_bytes = 1;
    REQUIRE_FALSE(encode_json_payload(
        schema,
        R"json({"name":"too long","gain":1.0,"count":1,"enabled":true,"samples":[]})json",
        limits)
                      .ok());

    limits = {};
    limits.max_array_elements = 1;
    REQUIRE_FALSE(encode_json_payload(
        schema,
        R"json({"name":"x","gain":1.0,"count":1,"enabled":true,"samples":[1,2]})json",
        limits)
                      .ok());
}

TEST_CASE("Stable ABI: tensor fields enforce shape and decode as arrays",
          "[unit][wire][stable_abi][tensor]") {
    contracts::PayloadSchema schema;
    schema.schema_id = "openocean.test.tensor.v1";
    schema.schema_version = "1";
    auto tensor = field("matrix", contracts::PayloadValueType::kTensorFloat64, true);
    tensor.shape = {2, 2};
    schema.fields = {tensor};

    auto encoded = encode_json_payload(schema, R"json({"matrix":[1,2,3,4]})json");
    REQUIRE(encoded.ok());
    auto decoded = decode_json_payload(schema, encoded.value());
    REQUIRE(decoded.ok());
    REQUIRE(nlohmann::ordered_json::parse(decoded.value()).at("matrix").size() == 4);

    REQUIRE_FALSE(encode_json_payload(schema, R"json({"matrix":[1,2,3]})json").ok());
    schema.fields[0].shape = {2, 0};
    REQUIRE_FALSE(encode_json_payload(schema, R"json({"matrix":[]})json").ok());
}

TEST_CASE("Stable ABI: envelope validation rejects incompatible and corrupt facts",
          "[unit][wire][stable_abi][envelope][defensive]") {
    auto schema = stable_schema();
    auto envelope = make_inline_payload_envelope(
        schema,
        "Request",
        R"json({"name":"x","gain":1.0,"count":1,"enabled":true,"samples":[]})json");
    REQUIRE(envelope.ok());

    auto broken = envelope.value();
    broken.envelope_version = 99;
    REQUIRE_FALSE(validate_payload_envelope(broken).ok());

    broken = envelope.value();
    broken.schema_id.clear();
    REQUIRE_FALSE(validate_payload_envelope(broken).ok());

    broken = envelope.value();
    broken.schema_id.push_back('\0');
    REQUIRE_FALSE(validate_payload_envelope(broken).ok());

    broken = envelope.value();
    broken.payload_digest = "xxh256:wrong";
    REQUIRE_FALSE(validate_payload_envelope(broken).ok());

    broken = envelope.value();
    broken.transport = "tcp";
    REQUIRE_FALSE(validate_payload_envelope(broken).ok());
}

TEST_CASE("Stable ABI: shared artifact envelopes serialize without inline payload",
          "[unit][wire][stable_abi][artifact]") {
    PayloadEnvelope envelope;
    envelope.transport = std::string(kSharedArtifactTransport);
    envelope.schema_id = "openocean.test.shared.v1";
    envelope.schema_version = "1";
    envelope.message_name = "SharedPayload";
    envelope.interface_hash = "xxh256:iface";
    envelope.payload_digest = "sha256:artifact";
    envelope.shared_artifact = descriptor();

    REQUIRE(envelope.uses_shared_artifact());
    REQUIRE_FALSE(envelope.uses_inline_payload());
    REQUIRE(validate_payload_envelope(envelope).ok());

    const auto json = payload_envelope_to_json(envelope);
    REQUIRE(json.find("shared_artifact") != std::string::npos);
    auto parsed = payload_envelope_from_json(json);
    REQUIRE(parsed.ok());
    REQUIRE(parsed.value().uses_shared_artifact());

    envelope.shared_artifact.artifact.digest.clear();
    REQUIRE_FALSE(validate_payload_envelope(envelope).ok());
}

TEST_CASE("Stable ABI: envelope parser rejects bad JSON and missing transports",
          "[unit][wire][stable_abi][envelope][defensive]") {
    REQUIRE_FALSE(payload_envelope_from_json("not json").ok());
    REQUIRE_FALSE(payload_envelope_from_json(R"json({"kind":"wrong"})json").ok());

    auto schema = stable_schema();
    auto envelope = make_inline_payload_envelope(
        schema,
        "Request",
        R"json({"name":"x","gain":1.0,"count":1,"enabled":true,"samples":[]})json");
    REQUIRE(envelope.ok());

    auto json = nlohmann::ordered_json::parse(payload_envelope_to_json(envelope.value()));
    json["inline_base64"] = "%%%%";
    REQUIRE_FALSE(payload_envelope_from_json(json.dump()).ok());

    PayloadEnvelope shared;
    shared.transport = std::string(kSharedArtifactTransport);
    shared.schema_id = "s";
    shared.schema_version = "1";
    shared.message_name = "m";
    shared.interface_hash = "h";
    shared.payload_digest = "d";
    auto shared_json = nlohmann::ordered_json::parse(payload_envelope_to_json(shared));
    REQUIRE_FALSE(payload_envelope_from_json(shared_json.dump()).ok());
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

TEST_CASE("Stable ABI: dotted fields round-trip nested payload objects",
          "[unit][wire][stable_abi][nested]") {
    contracts::PayloadSchema schema;
    schema.schema_id = "openocean.test.nested.v1";
    schema.schema_version = "1";
    schema.fields = {
        field("environment.model", contracts::PayloadValueType::kString, true),
        field("environment.depths", contracts::PayloadValueType::kArrayFloat64, true),
    };

    auto encoded = encode_json_payload(
        schema, R"json({"environment":{"model":"munk","depths":[0.0,1000.0]}})json");
    REQUIRE(encoded.ok());
    auto decoded = decode_json_payload(schema, encoded.value());
    REQUIRE(decoded.ok());
    const auto json = nlohmann::json::parse(decoded.value());
    REQUIRE(json.at("environment").at("model") == "munk");
    REQUIRE(json.at("environment").at("depths").size() == 2);

    REQUIRE_FALSE(encode_json_payload(
        schema, R"json({"environment":"not-an-object"})json").ok());

    auto conflicting = schema;
    conflicting.fields.insert(conflicting.fields.begin(),
                              field("environment", contracts::PayloadValueType::kString, true));
    auto conflict_bytes = encode_json_payload(
        conflicting,
        R"json({"environment":{"model":"munk","depths":[0.0]}})json");
    REQUIRE_FALSE(conflict_bytes.ok());
}
