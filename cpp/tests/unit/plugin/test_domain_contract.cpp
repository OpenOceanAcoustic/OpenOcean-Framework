#include <catch2/catch_test_macros.hpp>
#include <filesystem>
#include <optional>
#include "openocean/contracts/domain_contract.hpp"
#include "openocean/hashing/sha256.hpp"
#include "openocean/plugin/contract_package.hpp"
#include "openocean/plugin/sdk.hpp"
#include "openocean/resource/scoped_temp_dir.hpp"
using namespace openocean;
namespace {
std::string descriptor() {
    return R"({"format":"openocean.contract-package.v1","package":{"id":"test.base","version":"1"},"dependencies":[],"contracts":[{"id":"test.Point","version":"1","name":"Point","namespace":"test","fields":[{"id":"depth","type":"float64","min":0}]}]})";
}
struct Point { double depth=1; };
template<class A> void openocean_codec(A& archive,Point& value) { archive.field("depth",value.depth); }
struct Points { std::vector<Point> positions; std::optional<Point> reference; };
template<class A> void openocean_codec(A& archive,Points& value) { archive.field("positions",value.positions); archive.field("reference",value.reference); }
}
namespace openocean::plugin {
template<> struct ContractTraits<Point> {
    static EditorPayloadSpec schema() {
        auto schema=typed_payload<Point>("test.Point","1");
        schema.contract_package_closure={descriptor()};
        return schema;
    }
};
}
TEST_CASE("Domain digest uses standard exact-byte SHA256", "[domain][sdk]") {
    REQUIRE(hashing::sha256("")=="sha256:e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    REQUIRE(hashing::sha256("abc")=="sha256:ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
}
TEST_CASE("Typed node ports register one contract and retain explicit roles", "[domain][sdk]") {
    auto node=plugin::SdkNodeBuilder("point","Point")
        .input<Point>("first","source").input<Point>("second","receiver").output<Point>("result").build();
    auto spec=plugin::PluginSdkBuilder("test","Test","1").node(node).build();
    REQUIRE(spec.payloads.size()==1);
    REQUIRE(spec.nodes[0].input_ports.size()==2);
    REQUIRE(spec.nodes[0].input_ports[1].role=="receiver");
    const auto exported=plugin::export_editor_plugin(spec);
    REQUIRE(exported.ok());
    REQUIRE(plugin::PluginManifest::from_json(exported.manifest_json)==exported.manifest);
    const auto bytes=plugin::typed_payload_to_json(Points{{Point{3}},Point{4}}).dump();
    auto decoded=plugin::typed_payload_from_json<Points>(bytes);
    REQUIRE(decoded.ok());
    REQUIRE(decoded.value().positions.at(0).depth==3);
    REQUIRE(decoded.value().reference->depth==4);
}
TEST_CASE("Registered nested objects reject bounds and undeclared data", "[domain][sdk]") {
    auto registry=contracts::DomainContractRegistry::from_descriptors({descriptor()});
    REQUIRE(registry.ok());
    REQUIRE(registry.value().validate_value("test.Point","1",{{"depth",1}}).ok());
    const auto invalid=registry.value().validate_value("test.Point","1",{{"depth",-1}});
    REQUIRE_FALSE(invalid.ok());
    REQUIRE(invalid.field_path()=="test.Point.depth");
    REQUIRE_FALSE(registry.value().validate_value("test.Point","1",{{"depth",1},{"extra",2}}).ok());
    REQUIRE_FALSE(registry.value().validate_value("test.Point","2",{{"depth",1}}).ok());
    const auto schema=plugin::export_editor_payload_schema(plugin::ContractTraits<Point>::schema());
    REQUIRE_FALSE(wire::encode_json_payload(schema,R"({"depth":-1})").ok());
}
TEST_CASE("Domain packages install atomically and reject changed identities", "[domain][sdk]") {
    resource::ScopedTempDir dir("domain-contract-");
    const auto root=std::filesystem::path(dir.path());
    auto installed=plugin::install_contract_packages(root,{descriptor()});
    REQUIRE(installed.ok());
    REQUIRE(plugin::load_contract_packages(root,installed.value()).value()==std::vector<std::string>{descriptor()});
    REQUIRE_FALSE(plugin::install_contract_packages(root,{descriptor()+"\n"}).ok());
    REQUIRE(plugin::load_contract_packages(root,installed.value()).ok());
    auto wrong=installed.value(); wrong[0].digest=hashing::sha256("wrong");
    REQUIRE_FALSE(plugin::load_contract_packages(root,wrong).ok());
}
TEST_CASE("Unresolved, recursive and ambiguous domain dependencies fail", "[domain][sdk]") {
    auto json=nlohmann::json::parse(descriptor());
    json["dependencies"]={{{"package_id","missing"},{"version","1"},{"digest",hashing::sha256("x")}}};
    REQUIRE_FALSE(contracts::DomainContractRegistry::from_descriptors({json.dump()}).ok());
    json=nlohmann::json::parse(descriptor());
    json["contracts"][0]["fields"]={{{"id","self"},{"type","ref"},{"ref","test.Point"}}};
    REQUIRE_FALSE(contracts::DomainContractRegistry::from_descriptors({json.dump()}).ok());
    REQUIRE_FALSE(contracts::DomainContractRegistry::from_descriptors({descriptor(),descriptor()}).ok());
}
TEST_CASE("Python package kind is explicit and capability gated", "[domain][sdk]") {
    auto builder=plugin::InterfaceBindBuilder("test.python","Python","1");
    builder.node(plugin::SdkNodeBuilder("model","Model").input<Point>("point").output<Point>("result").build());
    builder.python_worker("worker.py");
    auto package=builder.build_package_spec();
    REQUIRE(package.execution.kind==plugin::PackageExecutionKind::kPythonWorker);
    REQUIRE(package.format==plugin::kPluginPackageSpecV3Format);
    auto json=plugin::plugin_package_spec_to_json(package);
    REQUIRE(plugin::plugin_package_spec_from_json(json.dump()).ok());
    json.erase("required_capabilities");
    REQUIRE_FALSE(plugin::plugin_package_spec_from_json(json.dump()).ok());
}
