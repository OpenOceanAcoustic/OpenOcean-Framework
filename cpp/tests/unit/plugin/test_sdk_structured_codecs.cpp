#include <catch2/catch_test_macros.hpp>
#include <limits>

#include "openocean/plugin/sdk.hpp"
#include "openocean/wire/stable_abi.hpp"
using namespace openocean;
namespace {
struct Values {
    std::uint64_t count = 0;
    double value = 0;
};
template <class Archive>
void openocean_codec(Archive& archive, Values& value) {
    archive.field("count", value.count);
    archive.field("value", value.value);
}
}  // namespace
TEST_CASE("SDK semantic payload codec keeps uint64 and rejects malformed legacy text",
          "[sdk][structured]") {
    Values value{UINT64_MAX, 1.2345678901234567};
    auto json = plugin::typed_payload_to_json(value);
    REQUIRE(json["count"].get<std::uint64_t>() == UINT64_MAX);
    auto restored = plugin::typed_payload_from_json_object<Values>(json);
    REQUIRE(restored.ok());
    REQUIRE(restored.value().count == value.count);
    REQUIRE(restored.value().value == value.value);
    REQUIRE(plugin::typed_payload_from_json<Values>("{\"count\":1,\"count\":2,\"value\":3}")
                .is_error());
    value.value = std::numeric_limits<double>::infinity();
    REQUIRE_THROWS(plugin::typed_payload_to_json(value));
}
TEST_CASE("Stable ABI object codecs retain explicit field order and object envelopes",
          "[sdk][structured]") {
    contracts::PayloadSchema schema;
    schema.schema_id = "example.payload";
    schema.schema_version = "1";
    contracts::FieldSchema field;
    field.id = "value";
    field.type = contracts::PayloadValueType::kFloat64;
    field.required = true;
    schema.fields.push_back(field);
    const auto canonical = wire::canonical_payload_schema_object(schema);
    REQUIRE(canonical.begin().key() == "format");
    REQUIRE(canonical.dump() == wire::canonical_payload_schema_json(schema));
    nlohmann::ordered_json object{{"value", 1.2345678901234567}};
    auto bytes = wire::encode_payload_object(schema, object);
    REQUIRE(bytes.ok());
    auto roundtrip = wire::decode_payload_object(schema, bytes.value());
    REQUIRE(roundtrip.ok());
    REQUIRE(roundtrip.value() == object);
    auto envelope = wire::make_inline_payload_envelope_object(schema, "message", object);
    REQUIRE(envelope.ok());
    auto encoded = wire::payload_envelope_to_json_object(envelope.value());
    auto decoded = wire::payload_envelope_from_json_object(encoded);
    REQUIRE(decoded.ok());
    REQUIRE(decoded.value().inline_payload == bytes.value());
    encoded["envelope_version"] = "bad";
    REQUIRE(wire::payload_envelope_from_json_object(encoded).is_error());
    REQUIRE(wire::encode_payload_object(schema, object, {.max_bytes = 1}).is_error());
}
TEST_CASE("Artifact semantic codecs preserve references and reject duplicate boundary keys",
          "[sdk][structured]") {
    contracts::ArtifactRef reference;
    reference.artifact_id = "id";
    reference.schema_id = "schema";
    reference.schema_version = "1";
    reference.size_bytes = UINT64_MAX;
    auto object = reference.to_json_object();
    auto parsed = contracts::ArtifactRef::from_json_object(object);
    REQUIRE(parsed.ok());
    REQUIRE(parsed.value() == reference);
    REQUIRE(contracts::ArtifactRef::from_json("{\"size_bytes\":1,\"size_bytes\":2}").is_error());
    object["size_bytes"] = -1;
    REQUIRE(contracts::ArtifactRef::from_json_object(object).is_error());
    REQUIRE(artifact::artifact_descriptor_from_json("{\"kind\":\"x\",\"kind\":\"y\"}").is_error());
}
TEST_CASE("Package parser rejects duplicate metadata before publishing a spec",
          "[sdk][structured]") {
    REQUIRE(
        plugin::plugin_package_spec_from_json("{\"format\":\"a\",\"format\":\"b\"}").is_error());
    REQUIRE(
        plugin::plugin_package_spec_from_json_object(nlohmann::ordered_json::array()).is_error());
}
