#pragma once
#include "openocean/plugin/sdk.hpp"
namespace acceptance {
inline constexpr auto plugin_id = "openocean.acceptance.reference";
inline constexpr auto node_id = "Acceptance.Reference";
inline constexpr auto input_schema = "acceptance.request.v1";
inline constexpr auto output_schema = "acceptance.response.v1";
inline openocean::plugin::PluginPackageSpec package(const std::filesystem::path& executable) {
    using namespace openocean;
    using namespace plugin;
    auto input = SdkPayloadBuilder(input_schema, "1")
                     .field("lhs", contracts::PayloadValueType::kFloat64, true, 1)
                     .field("rhs", contracts::PayloadValueType::kFloat64, true, 2)
                     .field("mode", contracts::PayloadValueType::kString, true, 3)
                     .field("delay_ms", contracts::PayloadValueType::kInt64, true, 4)
                     .field("artifact_bytes", contracts::PayloadValueType::kInt64, true, 5)
                     .field("evidence_path", contracts::PayloadValueType::kString, false, 6)
                     .build();
    auto output = SdkPayloadBuilder(output_schema, "1")
                      .field("result", contracts::PayloadValueType::kFloat64, true, 1)
                      .field("artifact_bytes", contracts::PayloadValueType::kInt64, true, 2)
                      .field("artifact_digest", contracts::PayloadValueType::kString, true, 3)
                      .build();
    auto spec = interface_bind(plugin_id, "Framework acceptance reference", "1.0.0")
                    .abi_version("openocean-stable-abi-v1")
                    .payload(input)
                    .payload(output)
                    .node(SdkNodeBuilder(node_id, "Reference calculation")
                              .input_schema(input_schema)
                              .output_schema(output_schema)
                              .build())
                    .node_role(node_id, PluginNodeRole::kAlgorithm)
                    .shared_artifact_capability(true)
                    .license_text("OpenOcean acceptance fixture\n")
                    .native_worker(executable, "runtime/" + executable.filename().string())
                    .build_package_spec();
#ifdef _WIN32
    // Package the exact adjacent toolchain DLL closure used by this fixture.
    for (const auto& file : std::filesystem::directory_iterator(executable.parent_path())) {
        if (file.is_regular_file() && file.path().extension() == ".dll") {
            auto locked = lock_package_runtime_file(file.path(),
                                                    "runtime/" + file.path().filename().string());
            if (!locked.ok()) throw std::runtime_error(locked.status().message());
            spec.execution.runtime_files.push_back(std::move(locked).value());
        }
    }
#endif
    return spec;
}
}  // namespace acceptance
