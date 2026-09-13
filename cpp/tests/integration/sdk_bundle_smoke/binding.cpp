#include "binding.h"

#include "model.h"

namespace openocean::sdk_smoke {

namespace {

constexpr std::string_view kInputSchema = "smoke.input.v1";
constexpr std::string_view kOutputSchema = "smoke.output.v1";

Result<SmokeResponse> run_smoke(const SmokeRequest& request,
                                plugin::WorkerInvocationContext& context) {
    if (context.node_id() != "sum") {
        return Result<SmokeResponse>::Error(
            ErrorCode::kInvalidArgument, "SDK worker did not receive the Framework node identity");
    }
    context.add_diagnostic(plugin::SdkLogLevel::kInfo,
                           "SDK generated worker executed the source model");
    return Result<SmokeResponse>::Ok(SmokeResponse{model::add(request.lhs, request.rhs)});
}

}  // namespace

plugin::CppModelPluginDefinition<SmokeRequest, SmokeResponse> build_smoke_plugin() {
    using namespace openocean::plugin;
    auto input = typed_payload<SmokeRequest>(std::string(kInputSchema), "1");
    auto output = typed_payload<SmokeResponse>(std::string(kOutputSchema), "1");
    auto node = SdkNodeBuilder("Smoke.Node", "Smoke Node")
                    .input_schema(input.schema_id)
                    .output_schema(output.schema_id)
                    .build();
    auto spec = interface_bind("openocean.test.sdk_smoke", "SDK Smoke", "1.0.0")
                    .abi_version("openocean-stable-abi-v1")
                    .payload(input)
                    .payload(output)
                    .node(node)
                    .license_text("SDK smoke license\n")
                    .node_role("Smoke.Node", PluginNodeRole::kAlgorithm)
                    .native_worker({}, "runtime/smoke_worker.exe")
                    .build_package_spec();
    return make_cpp_model_plugin<SmokeRequest, SmokeResponse>(
        std::move(spec), std::string(kInputSchema), std::string(kOutputSchema), &run_smoke);
}

}  // namespace openocean::sdk_smoke
