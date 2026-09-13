#include "openocean/plugin/sdk.hpp"


#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <limits>
#include <map>
#include <nlohmann/json.hpp>
#include <set>
#include <sstream>
#include <stdexcept>
#include <system_error>
#include <utility>


#include "sdk_diagnostics.hpp"
#include "sdk_files.hpp"

namespace openocean::plugin {
using OrderedJson = nlohmann::ordered_json;
namespace sdk_detail {}
using namespace sdk_detail;

namespace sdk_detail {
[[nodiscard]] EditorPayloadSpec arithmetic_request_payload() {
    EditorFieldSpec lhs;
    lhs.id = "lhs";
    lhs.display_name = "Left";
    lhs.type = contracts::PayloadValueType::kFloat64;
    lhs.required = true;
    lhs.unit = "1";
    lhs.description = "Left operand for the arithmetic example.";
    lhs.display_order = 1;

    EditorFieldSpec rhs;
    rhs.id = "rhs";
    rhs.display_name = "Right";
    rhs.type = contracts::PayloadValueType::kFloat64;
    rhs.required = true;
    rhs.unit = "1";
    rhs.description = "Right operand for the arithmetic example.";
    rhs.display_order = 2;

    return SdkPayloadBuilder(owned(kArithmeticRequestSchemaId), "1")
        .description("Stable request payload for the M14 SDK arithmetic example.")
        .field(std::move(lhs))
        .field(std::move(rhs))
        .build();
}
[[nodiscard]] EditorPayloadSpec arithmetic_result_payload() {
    EditorFieldSpec sum;
    sum.id = "sum";
    sum.display_name = "Sum";
    sum.type = contracts::PayloadValueType::kFloat64;
    sum.required = true;
    sum.unit = "1";
    sum.description = "Computed sum for the arithmetic example.";
    sum.display_order = 1;

    return SdkPayloadBuilder(owned(kArithmeticResultSchemaId), "1")
        .description("Stable result payload for the M14 SDK arithmetic example.")
        .field(std::move(sum))
        .build();
}
[[nodiscard]] EditorNodeSpec arithmetic_node() {
    return SdkNodeBuilder(owned(kArithmeticExampleNodeId), "Arithmetic Sum")
        .input_schema(owned(kArithmeticRequestSchemaId))
        .output_schema(owned(kArithmeticResultSchemaId))
        .input_mode(InputMode::kMemory)
        .streaming_mode(StreamingMode::kNone)
        .build();
}
[[nodiscard]] EditorPayloadSpec core_chain_request_payload() {
    auto number = [](std::string id, std::string display_name, std::string default_value,
                     std::size_t order) {
        EditorFieldSpec spec;
        spec.id = std::move(id);
        spec.display_name = std::move(display_name);
        spec.type = contracts::PayloadValueType::kFloat64;
        spec.required = true;
        spec.default_value = std::move(default_value);
        spec.unit = "1";
        spec.description = "Deterministic numeric input for the CoreChain APKG gate.";
        spec.display_order = order;
        spec.group = "Inputs";
        spec.visibility = "primary";
        spec.widget = "number";
        spec.connectable = true;
        return spec;
    };

    EditorFieldSpec mode;
    mode.id = "mode";
    mode.display_name = "Mode";
    mode.type = contracts::PayloadValueType::kString;
    mode.required = false;
    mode.default_value = "\"sum\"";
    mode.description = "Mock worker mode. CoreChain v1 uses sum.";
    mode.display_order = 3;
    mode.group = "Runtime";
    mode.visibility = "advanced";
    mode.widget = "select";
    mode.enum_values = {"sum"};
    mode.connectable = true;

    return SdkPayloadBuilder(owned(kCoreChainRequestSchemaId), "1")
        .description("Stable request payload for the OpenOcean CoreChain APKG gate.")
        .field(number("lhs", "Left", "1.0", 1))
        .field(number("rhs", "Right", "1.0", 2))
        .field(std::move(mode))
        .build();
}
[[nodiscard]] EditorPayloadSpec core_chain_result_payload() {
    EditorFieldSpec result;
    result.id = "result";
    result.display_name = "Result";
    result.type = contracts::PayloadValueType::kFloat64;
    result.required = true;
    result.unit = "1";
    result.description = "Computed sum emitted by the process worker.";
    result.display_order = 1;
    result.group = "Outputs";
    result.visibility = "primary";
    result.widget = "number";
    result.connectable = true;

    EditorFieldSpec mode;
    mode.id = "mode";
    mode.display_name = "Mode";
    mode.type = contracts::PayloadValueType::kString;
    mode.required = false;
    mode.description = "Worker mode echoed by the mock process worker.";
    mode.display_order = 2;
    mode.group = "Outputs";
    mode.visibility = "normal";
    mode.widget = "text";
    mode.connectable = true;

    return SdkPayloadBuilder(owned(kCoreChainResultSchemaId), "1")
        .description("Stable result payload for the OpenOcean CoreChain APKG gate.")
        .field(std::move(result))
        .field(std::move(mode))
        .build();
}
[[nodiscard]] EditorNodeSpec core_chain_node() {
    return SdkNodeBuilder(owned(kCoreChainNodeId), "CoreChain Sum")
        .input_schema(owned(kCoreChainRequestSchemaId))
        .output_schema(owned(kCoreChainResultSchemaId))
        .input_mode(InputMode::kMemory)
        .streaming_mode(StreamingMode::kNone)
        .build();
}
}  // namespace sdk_detail

PluginSdkPackage build_arithmetic_example_plugin_package() {
    auto request = arithmetic_request_payload();
    auto result = arithmetic_result_payload();
    auto node = arithmetic_node();

    PluginSdkPackage package;
    package.spec =
        PluginSdkBuilder(owned(kArithmeticExamplePluginId), "OpenOcean Arithmetic SDK Example",
                         owned(kArithmeticExamplePluginVersion))
            .abi_version("m14")
            .runtime_requirement(RuntimeRequirement{"openocean.runtime", ">=0.14"})
            .payload(request)
            .payload(result)
            .node(node)
            .build();

    package.export_result = export_editor_plugin(package.spec);
    package.stubs.descriptors = {
        build_cpp_sdk_stub_descriptor(package.spec),
        build_python_pydantic_stub_descriptor(package.spec, request, "SumRequestPayload"),
        build_python_pydantic_stub_descriptor(package.spec, result, "SumResultPayload"),
        build_command_executable_stub_descriptor(package.spec, node,
                                                 "${OPENOCEAN_PLUGIN_EXECUTABLE}"),
    };
    package.stubs.validation = validate_stub_package(package.stubs);
    return package;
}

PluginSdkPackage build_core_chain_process_worker_package(std::string worker_entrypoint) {
    SdkLogOptions log;
    log.enabled = true;
    log.minimum_level = SdkLogLevel::kDebug;
    log.capture_stdout = true;
    log.capture_stderr = true;
    log.include_payload_summary = true;
    log.include_artifact_summary = true;
    log.max_bytes_per_run = 64ULL * 1024U;
    log.attributes = {
        {"gate", "core_chain_full_e2e"},
        {"worker_protocol", "openocean.process_worker.v3"},
    };

    CertificationFaultFixture fault_fixture;
    fault_fixture.healthy_payload_json = R"({"lhs":20,"rhs":22})";
    fault_fixture.cases = {
        CertificationFaultCase{"crash", CertificationFaultKind::kWorkerCrash,
                               R"({"mode":"abrupt_exit"})", 1000, 1024ULL * 1024U},
        CertificationFaultCase{"timeout", CertificationFaultKind::kRunTimeout,
                               R"({"mode":"sleep","ms":500})", 50, 1024ULL * 1024U},
        CertificationFaultCase{"bad-json", CertificationFaultKind::kMalformedJson,
                               R"({"mode":"bad_json"})", 1000, 1024ULL * 1024U},
        CertificationFaultCase{"request-id", CertificationFaultKind::kRequestIdMismatch,
                               R"({"mode":"mismatch"})", 1000, 1024ULL * 1024U},
        CertificationFaultCase{"output-limit", CertificationFaultKind::kOutputLimit,
                               R"({"mode":"large_output","bytes":2048})", 1000, 256},
    };

    const auto packaged_worker =
        std::filesystem::path("runtime") / std::filesystem::path(worker_entrypoint).filename();
    auto builder = interface_bind(owned(kCoreChainPluginId), "OpenOcean CoreChain APKG Gate",
                                  owned(kCoreChainPluginVersion))
                       .abi_version("openocean.process.abi.v1")
                       .runtime_requirement(RuntimeRequirement{"openocean.runtime", ">=0.20"})
                       .payload(core_chain_request_payload())
                       .payload(core_chain_result_payload())
                       .node(core_chain_node())
                       .executor_kind(SdkExecutorKind::kProcessWorker)
                       .shared_artifact_capability(false);
    builder.command_entrypoint(std::move(worker_entrypoint));
    builder.sdk_log(std::move(log));
    builder.certification_fault_fixture(std::move(fault_fixture));
    auto package = builder.build_package();
    PluginPackageSpec package_spec;
    package_spec.plugin = package;
    package_spec.nodes.push_back(PackageNodeContract{owned(kCoreChainNodeId),
                                                     PluginNodeRole::kAlgorithm, std::nullopt,
                                                     PluginNodeActivationMode::kExecAction});
    package_spec.execution.kind = PackageExecutionKind::kNativeWorker;
    package_spec.execution.entrypoint = rel_string(packaged_worker);
    package.package_spec_json = plugin_package_spec_to_json(package_spec).dump();
    return package;
}

}  // namespace openocean::plugin
