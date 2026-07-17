#include "binding.h"

namespace openocean::sdk_smoke {

plugin::PluginPackageSpec build_smoke_plugin() {
    using namespace openocean::plugin;
    auto input = opaque_json_payload("smoke.input.v1", "1", "value");
    auto output = opaque_json_payload("smoke.output.v1", "1", "value");
    auto node = SdkNodeBuilder("Smoke.Node", "Smoke Node")
        .input_schema(input.schema_id)
        .output_schema(output.schema_id)
        .build();
    return interface_bind("openocean.test.sdk_smoke", "SDK Smoke", "1.0.0")
        .abi_version("openocean-stable-abi-v1")
        .payload(input)
        .payload(output)
        .node(node)
        .license_text("SDK smoke license\n")
        .node_role("Smoke.Node", PluginNodeRole::kAlgorithm)
        .native_worker({}, "runtime/smoke_worker.exe")
        .build_package_spec();
}

}  // namespace openocean::sdk_smoke
