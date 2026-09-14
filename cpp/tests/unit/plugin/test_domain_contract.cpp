#include <catch2/catch_test_macros.hpp>
#include <filesystem>
#include <optional>
#include <stdexcept>
#include <type_traits>

#include "openocean/artifact/artifact_transport.hpp"
#include "openocean/contracts/domain_contract.hpp"
#include "openocean/hashing/sha256.hpp"
#include "openocean/plugin/contract_package.hpp"
#include "openocean/plugin/sdk.hpp"
#include "openocean/resource/scoped_temp_dir.hpp"
#include "openocean/runtime/dag_executor.hpp"
#include "openocean/runtime/node_activation_engine.hpp"
#include "openocean/runtime/run_context.hpp"
using namespace openocean;
namespace {
std::string descriptor() {
    return R"({"format":"openocean.contract-package.v1","package":{"id":"test.base","version":"1"},"dependencies":[],"contracts":[{"id":"test.Point","version":"1","name":"Point","namespace":"test","fields":[{"id":"depth","type":"float64","min":0}]}]})";
}
struct Point {
    double depth = 1;
};
template <class A>
void openocean_codec(A& archive, Point& value) {
    archive.field("depth", value.depth);
}
struct Points {
    std::vector<Point> positions;
    std::optional<Point> reference;
};
template <class A>
void openocean_codec(A& archive, Points& value) {
    archive.field("positions", value.positions);
    archive.field("reference", value.reference);
}
}  // namespace
namespace openocean::plugin {
template <>
struct ContractTraits<Point> {
    static EditorPayloadSpec schema() {
        auto schema = typed_payload<Point>("test.Point", "1");
        schema.contract_package_closure = {descriptor()};
        return schema;
    }
};
}  // namespace openocean::plugin
namespace {
template <class Port>
concept AcceptedInput =
    requires(plugin::SdkNodeBuilder& builder, const Port& port) { builder.input(port); };
template <class Port>
concept AcceptedOutput =
    requires(plugin::SdkNodeBuilder& builder, const Port& port) { builder.output(port); };
static_assert(AcceptedInput<plugin::InputPort<Point>>);
static_assert(!AcceptedInput<plugin::OutputPort<Point>>);
static_assert(AcceptedOutput<plugin::OutputPort<Point>>);
static_assert(!AcceptedOutput<plugin::InputPort<Point>>);
static_assert(!std::is_convertible_v<plugin::InputPort<Points>, plugin::InputPort<Point>>);
static_assert(!std::is_convertible_v<const char*, plugin::InputPort<Point>>);
}  // namespace

TEST_CASE("Typed port objects preserve legacy wire identity", "[domain][sdk]") {
    const plugin::InputPort<Point> source("first", "source");
    const plugin::OutputPort<Point> result("result");
    const auto typed =
        plugin::SdkNodeBuilder("point", "Point").input(source).output(result).build();
    const auto legacy = plugin::SdkNodeBuilder("point", "Point")
                            .input<Point>("first", "source")
                            .output<Point>("result")
                            .build();
    const auto export_node = [](const plugin::EditorNodeSpec& node) {
        return plugin::export_editor_plugin(
            plugin::PluginSdkBuilder("test", "Test", "1").node(node).build());
    };
    const auto typed_export = export_node(typed);
    const auto legacy_export = export_node(legacy);
    REQUIRE(typed_export.ok());
    REQUIRE(legacy_export.ok());
    REQUIRE(typed_export.manifest_json == legacy_export.manifest_json);
    REQUIRE(typed.contract_payloads.size() == legacy.contract_payloads.size());
    REQUIRE(source.id() == "first");
    REQUIRE(source.role() == "source");
    REQUIRE_THROWS_AS(plugin::InputPort<Point>(""), std::invalid_argument);
}

TEST_CASE("Domain digest uses standard exact-byte SHA256", "[domain][sdk]") {
    REQUIRE(hashing::sha256("") ==
            "sha256:e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    REQUIRE(hashing::sha256("abc") ==
            "sha256:ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
}
TEST_CASE("Typed node ports register one contract and retain explicit roles", "[domain][sdk]") {
    auto node = plugin::SdkNodeBuilder("point", "Point")
                    .input<Point>("first", "source")
                    .input<Point>("second", "receiver")
                    .output<Point>("result")
                    .build();
    auto spec = plugin::PluginSdkBuilder("test", "Test", "1").node(node).build();
    REQUIRE(spec.payloads.size() == 1);
    REQUIRE(spec.nodes[0].input_ports.size() == 2);
    REQUIRE(spec.nodes[0].input_ports[1].role == "receiver");
    const auto exported = plugin::export_editor_plugin(spec);
    REQUIRE(exported.ok());
    REQUIRE(plugin::PluginManifest::from_json(exported.manifest_json) == exported.manifest);
    const auto bytes = plugin::typed_payload_to_json(Points{{Point{3}}, Point{4}}).dump();
    auto decoded = plugin::typed_payload_from_json<Points>(bytes);
    REQUIRE(decoded.ok());
    REQUIRE(decoded.value().positions.at(0).depth == 3);
    REQUIRE(decoded.value().reference->depth == 4);
}
TEST_CASE("Registered nested objects reject bounds and undeclared data", "[domain][sdk]") {
    auto registry = contracts::DomainContractRegistry::from_descriptors({descriptor()});
    REQUIRE(registry.ok());
    REQUIRE(registry.value().validate_value("test.Point", "1", {{"depth", 1}}).ok());
    const auto invalid = registry.value().validate_value("test.Point", "1", {{"depth", -1}});
    REQUIRE_FALSE(invalid.ok());
    REQUIRE(invalid.field_path() == "test.Point.depth");
    REQUIRE_FALSE(
        registry.value().validate_value("test.Point", "1", {{"depth", 1}, {"extra", 2}}).ok());
    REQUIRE_FALSE(registry.value().validate_value("test.Point", "2", {{"depth", 1}}).ok());
    const auto schema =
        plugin::export_editor_payload_schema(plugin::ContractTraits<Point>::schema());
    REQUIRE_FALSE(wire::encode_json_payload(schema, R"({"depth":-1})").ok());
}
TEST_CASE("Domain packages install atomically and reject changed identities", "[domain][sdk]") {
    resource::ScopedTempDir dir("domain-contract-");
    const auto root = std::filesystem::path(dir.path());
    auto installed = plugin::install_contract_packages(root, {descriptor()});
    REQUIRE(installed.ok());
    REQUIRE(plugin::load_contract_packages(root, installed.value()).value() ==
            std::vector<std::string>{descriptor()});
    REQUIRE_FALSE(plugin::install_contract_packages(root, {descriptor() + "\n"}).ok());
    REQUIRE(plugin::load_contract_packages(root, installed.value()).ok());
    auto wrong = installed.value();
    wrong[0].digest = hashing::sha256("wrong");
    REQUIRE_FALSE(plugin::load_contract_packages(root, wrong).ok());
}
TEST_CASE("Unresolved, recursive and ambiguous domain dependencies fail", "[domain][sdk]") {
    auto json = nlohmann::json::parse(descriptor());
    json["dependencies"] = {
        {{"package_id", "missing"}, {"version", "1"}, {"digest", hashing::sha256("x")}}};
    REQUIRE_FALSE(contracts::DomainContractRegistry::from_descriptors({json.dump()}).ok());
    json = nlohmann::json::parse(descriptor());
    json["contracts"][0]["fields"] = {{{"id", "self"}, {"type", "ref"}, {"ref", "test.Point"}}};
    REQUIRE_FALSE(contracts::DomainContractRegistry::from_descriptors({json.dump()}).ok());
    REQUIRE_FALSE(
        contracts::DomainContractRegistry::from_descriptors({descriptor(), descriptor()}).ok());
}
TEST_CASE("Python package kind is explicit and capability gated", "[domain][sdk]") {
    auto builder = plugin::InterfaceBindBuilder("test.python", "Python", "1");
    builder.node(plugin::SdkNodeBuilder("model", "Model")
                     .input<Point>("point")
                     .output<Point>("result")
                     .build());
    builder.python_worker("worker.py");
    auto package = builder.build_package_spec();
    REQUIRE(package.execution.kind == plugin::PackageExecutionKind::kPythonWorker);
    REQUIRE(package.format == plugin::kPluginPackageSpecV3Format);
    auto json = plugin::plugin_package_spec_to_json(package);
    REQUIRE(plugin::plugin_package_spec_from_json(json.dump()).ok());
    json.erase("required_capabilities");
    REQUIRE_FALSE(plugin::plugin_package_spec_from_json(json.dump()).ok());
}

TEST_CASE("New package versions cannot redefine an installed contract version", "[domain][sdk]") {
    resource::ScopedTempDir dir("domain-version-conflict-");
    auto first = plugin::install_contract_packages(dir.path(), {descriptor()});
    REQUIRE(first.ok());
    auto changed = nlohmann::json::parse(descriptor());
    changed["package"]["version"] = "2";
    changed["contracts"][0]["fields"][0]["min"] = -100;
    REQUIRE_FALSE(plugin::install_contract_packages(dir.path(), {changed.dump()}).ok());
    REQUIRE(plugin::load_contract_packages(dir.path(), first.value()).value() ==
            std::vector<std::string>{descriptor()});
}
TEST_CASE("Unknown package capabilities fail before executable resolution", "[domain][sdk]") {
    plugin::InterfaceBindBuilder builder("test.future", "Future", "1");
    builder.node(plugin::SdkNodeBuilder("model", "Model").output<Point>("result").build());
    builder.python_worker("worker.py");
    auto json = plugin::plugin_package_spec_to_json(builder.build_package_spec());
    json["required_capabilities"].push_back("unknown.future.v99");
    REQUIRE_FALSE(plugin::plugin_package_spec_from_json(json.dump()).ok());
}

TEST_CASE("Contract parsing is bounded and duplicate members cannot hide invalid values",
          "[domain][sdk]") {
    REQUIRE_FALSE(contracts::parse_contract_json(R"({"depth":-1,"depth":1})").ok());
    REQUIRE_FALSE(
        contracts::parse_contract_json(std::string(80, '[') + "0" + std::string(80, ']')).ok());
}

TEST_CASE("A reused package cannot bypass the dependency depth budget", "[domain][sdk]") {
    std::vector<std::string> closure;
    for (int index = 0; index < 17; ++index) {
        auto json = nlohmann::json::parse(descriptor());
        const auto id = std::string("package.") + (index < 10 ? "0" : "") + std::to_string(index);
        json["package"]["id"] = id;
        json["contracts"][0]["id"] = "type." + std::to_string(index);
        if (index > 0) {
            const auto previous = nlohmann::json::parse(closure.back());
            json["dependencies"] = {{{"package_id", previous["package"]["id"]},
                                     {"version", "1"},
                                     {"digest", hashing::sha256(closure.back())}}};
        }
        closure.push_back(json.dump());
    }
    REQUIRE_FALSE(contracts::DomainContractRegistry::from_descriptors(closure).ok());
}
TEST_CASE("Domain activation rejects bad input before invoking an executor", "[domain][runtime]") {
    compiler::ExecutionPlan plan;
    compiler::PlanNode node;
    node.node_id = "model";
    node.manifest_node_id = "Model";
    compiler::PlanPinContract pin;
    pin.pin_id = "point";
    pin.schema_id = "test.Point";
    pin.type_id = "json";
    pin.contract_schema_json =
        plugin::export_editor_payload_schema(plugin::ContractTraits<Point>::schema()).to_json();
    node.inputs.push_back(pin);
    plan.nodes.push_back(node);
    runtime::RunContext run("domain-input", "workflow");
    const std::string invalid = R"({"depth":-1})";
    run.put_data(runtime::ContextAddress::root(), node.node_id, pin.pin_id, pin.schema_id,
                 pin.type_id, {invalid.begin(), invalid.end()});
    bool invoked = false;
    runtime::NodeExecutorRegistry executors;
    REQUIRE(executors.register_executor("Model", [&](const auto&, auto&) { invoked = true; }));
    runtime::NodeActivationEngine engine(&executors, nullptr);
    const auto status =
        engine.execute(plan, node, run, runtime::ContextAddress::root(), "activate");
    REQUIRE_FALSE(status.ok());
    REQUIRE_FALSE(invoked);
}
TEST_CASE("Domain activation discards invalid outputs before frame commit", "[domain][runtime]") {
    compiler::ExecutionPlan plan;
    compiler::PlanNode node;
    node.node_id = "model";
    node.manifest_node_id = "Model";
    compiler::PlanPinContract pin;
    pin.pin_id = "point";
    pin.schema_id = "test.Point";
    pin.type_id = "json";
    pin.contract_schema_json =
        plugin::export_editor_payload_schema(plugin::ContractTraits<Point>::schema()).to_json();
    node.outputs.push_back(pin);
    plan.nodes.push_back(node);
    runtime::RunContext run("domain-output", "workflow");
    runtime::NodeExecutorRegistry executors;
    REQUIRE(executors.register_executor("Model", [&](const auto&, auto& context) {
        const std::string invalid = R"({"depth":-1})";
        context.put_data(node.node_id, pin.pin_id, pin.schema_id, pin.type_id,
                         {invalid.begin(), invalid.end()});
    }));
    runtime::NodeActivationEngine engine(&executors, nullptr);
    const auto status =
        engine.execute(plan, node, run, runtime::ContextAddress::root(), "activate");
    REQUIRE_FALSE(status.ok());
    REQUIRE_FALSE(run.has_data(runtime::ContextAddress::root(), node.node_id, pin.pin_id,
                               pin.schema_id, pin.type_id));
}

TEST_CASE("Direct SDK typed readers and writers enforce registered nested contracts",
          "[domain][sdk]") {
    REQUIRE(plugin::typed_payload_from_json<Point>(R"({"depth":2})").ok());
    REQUIRE_FALSE(plugin::typed_payload_from_json<Point>(R"({"depth":-1})").ok());
    REQUIRE_FALSE(plugin::typed_payload_from_json<Point>(R"({"depth":2,"extra":3})").ok());
    REQUIRE_THROWS_AS(plugin::typed_payload_to_json(Point{-1}), std::invalid_argument);
    auto downgraded = plugin::export_editor_payload_schema(plugin::ContractTraits<Point>::schema());
    downgraded.contract_package_closure.clear();
    REQUIRE_FALSE(plugin::make_typed_payload_envelope(downgraded, "point", Point{1}).ok());
}

namespace {
std::string versioned_descriptor(std::string version) {
    auto json = nlohmann::json::parse(descriptor());
    json["package"]["version"] = std::move(version);
    return json.dump();
}
}  // namespace
TEST_CASE("Authoring ranges resolve highest SemVer once and leave old locks fixed",
          "[domain][sdk][versions]") {
    resource::ScopedTempDir dir("domain-ranges-");
    for (const auto* version : {"1.2.0", "1.2.9", "1.9.0", "1.10.0"})
        REQUIRE(
            plugin::install_contract_packages(dir.path(), {versioned_descriptor(version)}).ok());
    auto major = nlohmann::json::parse(versioned_descriptor("2.0.0"));
    major["contracts"][0]["id"] = "test.Point.v2";
    REQUIRE(plugin::install_contract_packages(dir.path(), {major.dump()}).ok());
    auto caret = plugin::resolve_contract_packages(dir.path(), {{"test.base", "^1.2.0"}});
    REQUIRE(caret.ok());
    REQUIRE(caret.value().lock.at(0).version == "1.10.0");
    auto tilde = plugin::resolve_contract_packages(dir.path(), {{"test.base", "~1.2.0"}});
    REQUIRE(tilde.ok());
    REQUIRE(tilde.value().lock.at(0).version == "1.2.9");
    auto comparison =
        plugin::resolve_contract_packages(dir.path(), {{"test.base", ">=1.2.0 <1.10.0"}});
    REQUIRE(comparison.ok());
    REQUIRE(comparison.value().lock.at(0).version == "1.9.0");
    REQUIRE(plugin::install_contract_packages(dir.path(), {versioned_descriptor("1.11.0")}).ok());
    REQUIRE(plugin::load_contract_packages(dir.path(), caret.value().lock).value() ==
            caret.value().descriptors);
    REQUIRE(plugin::resolve_contract_packages(dir.path(), {{"test.base", "^1.2.0"}})
                .value()
                .lock.at(0)
                .version == "1.11.0");
    REQUIRE(plugin::resolve_contract_packages(dir.path(), {{"test.base", "1.2.0"}})
                .value()
                .lock.at(0)
                .version == "1.2.0");
    REQUIRE_FALSE(plugin::resolve_contract_packages(dir.path(), {{"test.base", "^3.0.0"}}).ok());
    REQUIRE(plugin::load_contract_packages(dir.path(), tilde.value().lock).ok());
}
TEST_CASE("Prerelease ranges require an explicit matching version tuple",
          "[domain][sdk][versions]") {
    resource::ScopedTempDir dir("domain-prereleases-");
    for (const auto* version : {"1.0.0", "1.1.0-alpha.2", "1.1.0-alpha.10", "1.2.0-alpha.99"})
        REQUIRE(
            plugin::install_contract_packages(dir.path(), {versioned_descriptor(version)}).ok());
    auto stable = plugin::resolve_contract_packages(dir.path(), {{"test.base", "^1.0.0"}});
    REQUIRE(stable.ok());
    REQUIRE(stable.value().lock.at(0).version == "1.0.0");
    auto alpha =
        plugin::resolve_contract_packages(dir.path(), {{"test.base", ">=1.1.0-alpha.1 <2.0.0"}});
    REQUIRE(alpha.ok());
    REQUIRE(alpha.value().lock.at(0).version == "1.1.0-alpha.10");
    REQUIRE_FALSE(plugin::resolve_contract_packages(dir.path(), {{"test.base", "~1.1.0"}}).ok());
}
TEST_CASE("Version syntax and equal precedence never silently select a build",
          "[domain][sdk][versions]") {
    resource::ScopedTempDir dir("domain-build-precedence-");
    for (const auto* version : {"1.0.0+one", "1.0.0+two"})
        REQUIRE(
            plugin::install_contract_packages(dir.path(), {versioned_descriptor(version)}).ok());
    REQUIRE_FALSE(plugin::resolve_contract_packages(dir.path(), {{"test.base", "^1.0.0"}}).ok());
    auto exact = plugin::resolve_contract_packages(dir.path(), {{"test.base", "=1.0.0+two"}});
    REQUIRE(exact.ok());
    REQUIRE(exact.value().lock.at(0).version == "1.0.0+two");
    for (const auto* unsupported :
         {"*", "1.0", "1.x", "latest", "1.0.0 || 2.0.0", ">=01.0.0", "^0.0.18446744073709551615"})
        REQUIRE_FALSE(
            plugin::resolve_contract_packages(dir.path(), {{"test.base", unsupported}}).ok());
}
TEST_CASE("Caret zero major bounds follow the first nonzero component", "[domain][sdk][versions]") {
    resource::ScopedTempDir dir("domain-zero-major-");
    for (const auto* version : {"0.0.3", "0.0.4", "0.2.3", "0.2.9", "0.3.0"})
        REQUIRE(
            plugin::install_contract_packages(dir.path(), {versioned_descriptor(version)}).ok());
    REQUIRE(plugin::resolve_contract_packages(dir.path(), {{"test.base", "^0.0.3"}})
                .value()
                .lock.at(0)
                .version == "0.0.3");
    REQUIRE(plugin::resolve_contract_packages(dir.path(), {{"test.base", "^0.2.3"}})
                .value()
                .lock.at(0)
                .version == "0.2.9");
}
TEST_CASE("Resolution honors exact dependency digests and diagnoses root conflicts",
          "[domain][sdk][versions]") {
    resource::ScopedTempDir dir("domain-range-dependencies-");
    const auto base = versioned_descriptor("1.0.0");
    auto top = nlohmann::json::parse(versioned_descriptor("1.0.0"));
    top["package"]["id"] = "test.consumer";
    top["contracts"][0]["id"] = "test.Consumer";
    top["dependencies"] = {
        {{"package_id", "test.base"}, {"version", "1.0.0"}, {"digest", hashing::sha256(base)}}};
    REQUIRE(plugin::install_contract_packages(dir.path(), {base, top.dump()}).ok());
    REQUIRE(plugin::install_contract_packages(dir.path(), {versioned_descriptor("1.1.0")}).ok());
    auto resolved = plugin::resolve_contract_packages(dir.path(), {{"test.consumer", "^1.0.0"}});
    REQUIRE(resolved.ok());
    REQUIRE(resolved.value().lock.size() == 2);
    REQUIRE(resolved.value().lock.at(0).version == "1.0.0");
    REQUIRE_FALSE(plugin::resolve_contract_packages(
                      dir.path(), {{"test.consumer", "^1.0.0"}, {"test.base", "^1.0.0"}})
                      .ok());
}
TEST_CASE("Required contract defaults allow omission but never explicit null", "[domain][sdk]") {
    auto json = nlohmann::json::parse(descriptor());
    json["contracts"][0]["fields"][0]["default"] = 4;
    auto registry = contracts::DomainContractRegistry::from_descriptors({json.dump()});
    REQUIRE(registry.ok());
    REQUIRE(registry.value().validate_value("test.Point", "1", nlohmann::json::object()).ok());
    REQUIRE_FALSE(registry.value().validate_value("test.Point", "1", {{"depth", nullptr}}).ok());
    json["contracts"][0]["fields"][0]["default"] = -1;
    auto invalid_default = contracts::DomainContractRegistry::from_descriptors({json.dump()});
    REQUIRE(invalid_default.ok());
    REQUIRE_FALSE(
        invalid_default.value().validate_value("test.Point", "1", nlohmann::json::object()).ok());
}

TEST_CASE("Registered artifact fields reject unknown markers versions and transports",
          "[domain][sdk]") {
    auto descriptor_json = nlohmann::json::parse(descriptor());
    descriptor_json["contracts"][0]["fields"] = {{{"id", "data"}, {"type", "artifact"}}};
    auto registry = contracts::DomainContractRegistry::from_descriptors({descriptor_json.dump()});
    REQUIRE(registry.ok());
    artifact::ArtifactDescriptor artifact;
    artifact.artifact = {"sample",
                         "test.values",
                         "1",
                         "application/octet-stream",
                         "file:///data.bin",
                         "sha256:" + std::string(64, 'a'),
                         16,
                         "source",
                         "test.provider",
                         "1.0.0"};
    artifact.transport.kind = artifact::ArtifactTransportKind::kFile;
    auto value = nlohmann::json{
        {"data", nlohmann::json::parse(artifact::artifact_descriptor_to_json(artifact))}};
    REQUIRE(registry.value().validate_value("test.Point", "1", value).ok());
    value["data"]["descriptor_version"] = 2;
    REQUIRE_FALSE(registry.value().validate_value("test.Point", "1", value).ok());
    value["data"]["descriptor_version"] = 1;
    value["data"]["kind"] = "unknown";
    REQUIRE_FALSE(registry.value().validate_value("test.Point", "1", value).ok());
    value["data"]["kind"] = "openocean.artifact_descriptor";
    value["data"]["transport"]["kind"] = "unknown";
    REQUIRE_FALSE(registry.value().validate_value("test.Point", "1", value).ok());
}
