#include <catch2/catch_test_macros.hpp>
#include <chrono>
#include <fstream>
#include <limits>

#include "openocean/contracts/identifiers.hpp"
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

TEST_CASE("SDK metadata keeps object state and rejects dual legacy representations",
          "[sdk][structured]") {
    plugin::PluginStubDescriptor descriptor;
    descriptor.body = nlohmann::ordered_json{{"text", "{literal}"}};
    REQUIRE(plugin::plugin_stub_body(descriptor).ok());
    REQUIRE(descriptor.body_json.empty());
    descriptor.body_json = "{}";
    REQUIRE(plugin::plugin_stub_body(descriptor).is_error());
    plugin::PluginSdkPackage package;
    package.package_spec = nlohmann::ordered_json::object();
    REQUIRE(plugin::sdk_package_spec_object(package).ok());
    package.package_spec_json = "{}";
    REQUIRE(plugin::sdk_package_spec_object(package).is_error());
    contracts::FieldSchema field;
    field.type = contracts::PayloadValueType::kString;
    field.default_value_object = "{literal}";
    auto value = field.resolved_default();
    REQUIRE(value.ok());
    REQUIRE(value.value() == nlohmann::json("{literal}"));
    field.default_value = "legacy";
    REQUIRE(field.resolved_default().is_error());
    auto object_field = field;
    object_field.default_value.clear();
    object_field.default_value_object = "legacy";
    field.default_value_object.reset();
    REQUIRE(field == object_field);
    value = field.resolved_default();
    REQUIRE(value.ok());
    REQUIRE(value.value() == nlohmann::json("legacy"));
}
TEST_CASE("Package identity separates delimiter-bearing components", "[sdk][structured]") {
    const auto left = contracts::PackageVersionKey::parse("alpha@beta", "gamma");
    const auto right = contracts::PackageVersionKey::parse("alpha", "beta@gamma");
    REQUIRE(left.ok());
    REQUIRE(right.ok());
    REQUIRE(left.value() != right.value());
    REQUIRE(left.value().legacy_text().is_error());
    REQUIRE(contracts::PackageVersionKey::parse_legacy("alpha@beta@gamma").is_error());
    const auto regular = contracts::PackageVersionKey::parse_legacy("alpha@1.2.3");
    REQUIRE(regular.ok());
    REQUIRE(regular.value().package_id.value() == "alpha");
    REQUIRE(regular.value().version.value() == "1.2.3");
    REQUIRE(
        plugin::PluginManifest::parse_json("{\"plugin_id\":\"a\",\"plugin_id\":\"b\"}").is_error());
}

TEST_CASE("Structured metadata capabilities guard defaults and literal composite paths",
          "[sdk][structured]") {
    plugin::PluginPackageSpec spec;
    spec.format = std::string(plugin::kPluginPackageSpecV3Format);
    plugin::EditorPayloadSpec payload;
    payload.schema_id = "example.schema";
    payload.schema_version = "1";
    plugin::EditorFieldSpec field;
    field.id = "value";
    field.type = contracts::PayloadValueType::kString;
    field.default_value_object = "{literal}";
    payload.fields.push_back(field);
    spec.plugin.spec.payloads.push_back(payload);
    auto encoded = plugin::plugin_package_spec_to_json(spec);
    REQUIRE(encoded["plugin"]["payloads"][0]["fields"][0]["default_value_object"] == "{literal}");
    REQUIRE(encoded["required_capabilities"] ==
            nlohmann::ordered_json::array({"domain_contracts.v1", "structured_values.v1"}));
    encoded["required_capabilities"] = nlohmann::ordered_json::array({"domain_contracts.v1"});
    auto refused = plugin::plugin_package_spec_from_json_object(encoded);
    REQUIRE(refused.is_error());
    REQUIRE(refused.status().message().find("structured_values.v1") != std::string::npos);
    plugin::CompositeProgramSpec composite;
    plugin::CompositePublicPortBinding binding;
    auto path = core::FieldPath::from_segments({core::FieldPathSegment::key("literal.dot")});
    REQUIRE(path.ok());
    binding.path = std::move(path).value();
    composite.public_bindings.push_back(binding);
    spec.execution.composite = std::move(composite);
    encoded = plugin::plugin_package_spec_to_json(spec);
    REQUIRE(encoded["execution"]["composite"]["public_bindings"][0]["path"] ==
            nlohmann::json::array({"literal.dot"}));
    spec.format = std::string(plugin::kPluginPackageSpecV2Format);
    REQUIRE_THROWS(plugin::plugin_package_spec_to_json(spec));
}

TEST_CASE("Stable ABI respects literal FieldPath keys and certification keeps objects",
          "[sdk][structured]") {
    contracts::PayloadSchema schema;
    schema.schema_id = "literal.path";
    schema.schema_version = "1";
    contracts::FieldSchema field;
    field.id = "display";
    field.type = contracts::PayloadValueType::kString;
    field.required = true;
    auto path = core::FieldPath::from_segments({core::FieldPathSegment::key("literal.key")});
    REQUIRE(path.ok());
    field.path = path.value();
    schema.fields.push_back(field);
    auto legacy_schema = schema;
    legacy_schema.fields.front().path.reset();
    REQUIRE(wire::interface_hash_for_schema(schema) !=
            wire::interface_hash_for_schema(legacy_schema));
    auto equivalent = core::FieldPath::parse_legacy_dot(field.id);
    REQUIRE(equivalent.ok());
    auto normalized = legacy_schema;
    normalized.fields.front().path = equivalent.value();
    REQUIRE(wire::interface_hash_for_schema(normalized) ==
            wire::interface_hash_for_schema(legacy_schema));
    auto encoded =
        wire::encode_payload_object(schema, nlohmann::ordered_json{{"literal.key", "value"}});
    REQUIRE(encoded.ok());
    auto decoded = wire::decode_payload_object(schema, encoded.value());
    REQUIRE(decoded.ok());
    REQUIRE(decoded.value().at("literal.key") == "value");
    plugin::CertificationFaultFixture fixture;
    fixture.healthy_payload = nlohmann::ordered_json{{"literal", "{not a document}"}};
    plugin::CertificationFaultCase fault;
    fault.id = "crash";
    fault.kind = plugin::CertificationFaultKind::kWorkerCrash;
    fault.payload = nlohmann::ordered_json{{"value", 1}};
    fixture.cases.push_back(fault);
    auto restored = plugin::certification_fault_fixture_from_json_object(
        plugin::certification_fault_fixture_to_json(fixture));
    REQUIRE(restored.ok());
    REQUIRE(restored.value().healthy_payload_json.empty());
    REQUIRE(restored.value().cases.front().payload_json.empty());
    REQUIRE(restored.value().healthy_payload == fixture.healthy_payload);
    fault.payload_json = "{}";
    REQUIRE(fault.resolved_payload().is_error());
}

TEST_CASE("SDK arithmetic byte boundary rejects nonfinite inputs", "[sdk][structured]") {
    REQUIRE_THROWS_AS(
        plugin::arithmetic_example_input_payload(std::numeric_limits<double>::infinity(), 1.0),
        std::invalid_argument);
}

TEST_CASE("APKG inspection bounds metadata before parsing", "[sdk][structured]") {
    const auto root = std::filesystem::temp_directory_path() /
                      ("sdk-metadata-budget-" +
                       std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    std::filesystem::create_directory(root);
    struct Cleanup {
        std::filesystem::path root;
        ~Cleanup() {
            std::error_code ec;
            std::filesystem::remove_all(root, ec);
        }
    } cleanup{root};
    {
        std::ofstream stream(root / "package.json", std::ios::binary);
        stream.seekp(16U * 1024U * 1024U);
        stream.put(' ');
    }
    auto inspected = plugin::inspect_apkg_package(root);
    REQUIRE(inspected.is_error());
    REQUIRE(inspected.status().code() == ErrorCode::kResourceExhausted);
}
