#include "sdk_validation.hpp"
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

inline constexpr std::uint64_t kMaxSdkLogBytesPerRun = 16ULL * 1024ULL * 1024U;

contracts::ContractValidationResult validate_stub_package(const PluginStubPackage& package) {
    contracts::ContractValidationResult result = package.validation;
    if (package.descriptors.empty()) {
        add_error(
            result, "OO-SDK-STUB-001", "stub package must contain at least one descriptor",
            "descriptors",
            "Generate SDK, Python, or command descriptors before publishing a plugin package.");
        return result;
    }

    std::set<std::string> names;
    for (std::size_t index = 0; index < package.descriptors.size(); ++index) {
        const auto& descriptor = package.descriptors[index];
        const auto base = "descriptors[" + std::to_string(index) + "]";

        if (descriptor.target == PluginStubTarget::kUnknown) {
            add_error(result, "OO-SDK-STUB-002", "stub target is unknown", base + ".target",
                      "Use cpp_sdk, python_pydantic, command_executable, or process_worker.");
        }
        if (descriptor.name.empty()) {
            add_error(result, "OO-SDK-STUB-003", "stub descriptor name is required", base + ".name",
                      "Give every generated stub a stable name.");
        } else if (!names.insert(descriptor.name).second) {
            add_error(result, "OO-SDK-STUB-004",
                      "duplicate stub descriptor name: " + descriptor.name, base + ".name",
                      "Use unique descriptor names inside one package.");
        }
        if (descriptor.plugin_id.empty()) {
            add_error(result, "OO-SDK-STUB-005", "stub descriptor plugin_id is required",
                      base + ".plugin_id", "Copy plugin_id from the exported plugin spec.");
        }
        if (descriptor.plugin_version.empty()) {
            add_error(result, "OO-SDK-STUB-006", "stub descriptor plugin_version is required",
                      base + ".plugin_version",
                      "Copy plugin version from the exported plugin spec.");
        }
        if (descriptor.entrypoint.empty()) {
            add_error(result, "OO-SDK-STUB-007", "stub descriptor entrypoint is required",
                      base + ".entrypoint",
                      "Declare the generated class, factory, or executable token.");
        }
        if (descriptor.body_json.empty()) {
            add_error(result, "OO-SDK-STUB-008", "stub descriptor body_json is required",
                      base + ".body_json",
                      "Generate ordered JSON metadata for editor and SDK audit.");
        } else {
            const auto parsed = OrderedJson::parse(descriptor.body_json, nullptr, false);
            if (parsed.is_discarded() || !parsed.is_object()) {
                add_error(result, "OO-SDK-STUB-009",
                          "stub descriptor body_json must be a JSON object", base + ".body_json",
                          "Serialize stub metadata as a JSON object.");
            }
        }
        if (descriptor.target == PluginStubTarget::kPythonPydantic) {
            if (descriptor.schema_id.empty() || descriptor.schema_version.empty()) {
                add_error(result, "OO-SDK-STUB-010",
                          "python payload stub requires schema_id and schema_version",
                          base + ".schema_id",
                          "Bind generated Pydantic classes to a payload schema contract.");
            }
            if (descriptor.field_order.empty()) {
                add_error(result, "OO-SDK-STUB-011",
                          "python payload stub requires ordered field metadata",
                          base + ".field_order",
                          "Keep editor display order stable in generated stubs.");
            }
        }
        if ((descriptor.target == PluginStubTarget::kCommandExecutable ||
             descriptor.target == PluginStubTarget::kProcessWorker) &&
            descriptor.manifest_node_id.empty()) {
            add_error(result, "OO-SDK-STUB-012",
                      "process executable stub requires manifest_node_id",
                      base + ".manifest_node_id",
                      "Bind the executable contract to the node it implements.");
        }
        if (descriptor.requires_shared_artifacts &&
            descriptor.target != PluginStubTarget::kProcessWorker) {
            add_error(result, "OO-SDK-STUB-013",
                      "shared artifact capability requires a process worker stub",
                      base + ".requires_shared_artifacts",
                      "Use executor_kind(process_worker) for framework-owned shared artifacts.");
        }
    }
    return result;
}

contracts::ContractValidationResult validate_sdk_log_options(const SdkLogOptions& options) {
    contracts::ContractValidationResult result;
    if (options.minimum_level == SdkLogLevel::kUnknown) {
        add_error(result, "OO-SDK-LOG-001", "SDK developer log level is unknown",
                  "sdk_log.minimum_level", "Use trace, debug, info, warning, or error.");
    }
    if (options.max_bytes_per_run == 0U || options.max_bytes_per_run > kMaxSdkLogBytesPerRun) {
        add_error(result, "OO-SDK-LOG-002",
                  "SDK developer log byte budget is outside the allowed range",
                  "sdk_log.max_bytes_per_run", "Use a value between 1 byte and 16 MiB per run.");
    }
    if (unsafe_relative_path(options.relative_log_path) ||
        !path_is_under_logs(options.relative_log_path)) {
        add_error(result, "OO-SDK-LOG-003",
                  "SDK developer log path must be a safe relative path under logs/",
                  "sdk_log.relative_log_path",
                  "Use a package-local path such as logs/openocean_sdk.log.");
    }
    if (options.attributes.size() > 32U) {
        add_error(result, "OO-SDK-LOG-004", "SDK developer log attributes exceed the v1 limit",
                  "sdk_log.attributes", "Keep SDK log attributes small and declarative.");
    }
    std::size_t index = 0;
    for (const auto& [key, value] : options.attributes) {
        const auto base = "sdk_log.attributes[" + std::to_string(index) + "]";
        if (key.empty() || key.size() > 64U || contains_nul(key)) {
            add_error(result, "OO-SDK-LOG-005", "SDK developer log attribute key is invalid",
                      base + ".key", "Use short UTF-8 keys without NUL bytes.");
        }
        if (value.size() > 256U || contains_nul(value)) {
            add_error(result, "OO-SDK-LOG-006", "SDK developer log attribute value is invalid",
                      base + ".value", "Use short UTF-8 values without NUL bytes.");
        }
        ++index;
    }
    return result;
}

contracts::ContractValidationResult validate_generated_files(
    const std::vector<GeneratedFile>& files) {
    contracts::ContractValidationResult result;
    if (files.empty()) {
        add_error(result, "OO-SDK-FILE-001", "SDK generated file set must not be empty", "files",
                  "Generate manifest, schema, stubs, and package metadata before packaging.");
        return result;
    }

    std::set<std::string> paths;
    for (std::size_t index = 0; index < files.size(); ++index) {
        const auto& file = files[index];
        const auto base = "files[" + std::to_string(index) + "]";
        const auto path = rel_string(file.relative_path);
        if (file.kind == GeneratedFileKind::kUnknown) {
            add_error(result, "OO-SDK-FILE-002", "generated file kind is unknown", base + ".kind",
                      "Use a declared SDK generated file kind.");
        }
        if (unsafe_relative_path(file.relative_path)) {
            add_error(result, "OO-SDK-FILE-003", "generated file path is unsafe: " + path,
                      base + ".relative_path",
                      "Use a non-empty relative path without absolute roots or parent-directory "
                      "traversal.");
        } else if (!paths.insert(path).second) {
            add_error(result, "OO-SDK-FILE-004", "duplicate generated file path: " + path,
                      base + ".relative_path", "Every generated file path must be unique.");
        }
        if (file.kind != GeneratedFileKind::kRuntimeBinary &&
            file.kind != GeneratedFileKind::kBundledPackage && contains_nul(file.content)) {
            add_error(result, "OO-SDK-FILE-005", "generated file content contains NUL bytes",
                      base + ".content",
                      "Only runtime binaries and validated bundled APKG files may be binary.");
        }
    }
    return result;
}

}  // namespace openocean::plugin
