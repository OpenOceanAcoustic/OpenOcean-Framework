#include <filesystem>
#include <map>
#include <nlohmann/json.hpp>
#include <system_error>
#include <utility>

#include "openocean/plugin/sdk.hpp"
#include "openocean/wire/stable_abi.hpp"
#include "sdk_codegen.hpp"
#include "sdk_diagnostics.hpp"
#include "sdk_files.hpp"

namespace openocean::plugin {
using OrderedJson = nlohmann::ordered_json;
namespace sdk_detail {}
using namespace sdk_detail;

Result<ApkgPackage> build_apkg_package(const PluginSdkPackage& package,
                                       const std::filesystem::path& package_root,
                                       const ApkgBuildOptions& options) {
    if (!package.ok()) {
        return Result<ApkgPackage>::Error(validation_status(
            package.export_result.validation.ok() ? package.stubs.validation
                                                  : package.export_result.validation,
            "cannot build .apkg from invalid SDK package"));
    }
    if (package.certification_fault_fixture.has_value()) {
        const auto fixture_validation =
            validate_certification_fault_fixture(*package.certification_fault_fixture);
        if (!fixture_validation.ok()) {
            return Result<ApkgPackage>::Error(
                validation_status(fixture_validation,
                                  "cannot build .apkg with an invalid certification fault fixture",
                                  "certification_fault_fixture"));
        }
    }
    if (package_root.empty() || package_root.extension() != ".apkg") {
        return Result<ApkgPackage>::Error(sdk_status(
            ErrorCode::kInvalidArgument, "SDK package root must use .apkg directory extension",
            "package_root", "Use a directory path such as openocean.example-1.0.0.apkg."));
    }

    std::error_code ec;
    if (std::filesystem::exists(package_root, ec) && !ec) {
        if (!std::filesystem::is_directory(package_root, ec) || ec) {
            return Result<ApkgPackage>::Error(sdk_status(
                ErrorCode::kInvalidArgument, "SDK package root exists and is not a directory",
                "package_root", "Choose a fresh .apkg directory path."));
        }
        if (std::filesystem::directory_iterator(package_root, ec) !=
            std::filesystem::directory_iterator()) {
            return Result<ApkgPackage>::Error(
                sdk_status(ErrorCode::kInvalidArgument, "SDK package root already contains files",
                           "package_root", "Build into a fresh .apkg directory."));
        }
    }

    std::vector<GeneratedFile> files;
    try {
        files = generate_sdk_files(package, options);
    } catch (const std::exception& error) {
        return Result<ApkgPackage>::Error(
            sdk_status(ErrorCode::kParseError, error.what(), "sdk.generated_files",
                       "Repair invalid SDK metadata before building."));
    }
    OrderedJson metadata;
    metadata["format"] = "openocean.apkg.directory.v1";
    metadata["package_name"] = options.package_name.empty()
                                   ? package.spec.plugin_id + "-" + package.spec.version
                                   : options.package_name;
    metadata["plugin_id"] = package.spec.plugin_id;
    metadata["plugin_version"] = package.spec.version;
    metadata["abi_version"] = package.spec.abi_version;
    metadata["sdk"] = "openocean.sdk.toolchain.v1";
    metadata["stable_abi_version"] = std::string(wire::kStableAbiVersion);
    metadata["payload_encoding"] = std::string(wire::kStablePayloadEncoding);
    metadata["sdk_log"] = sdk_log_options_json(package.sdk_log);
    metadata["interfaces"] = OrderedJson::array();
    for (const auto& payload : package.export_result.payloads) {
        metadata["interfaces"].push_back(interface_package_entry(payload.schema));
    }
    metadata["capabilities"] = OrderedJson{
        {"process_worker", false},
        {"shared_artifacts", false},
    };
    metadata["certification"] = OrderedJson::object();
    if (package.certification_fault_fixture.has_value()) {
        metadata["certification"] = OrderedJson{
            {"fault_fixture_path", owned(kCertificationFaultFixturePath)},
            {"fault_fixture_format", package.certification_fault_fixture->format},
            {"fault_fixture_version", package.certification_fault_fixture->format_version},
        };
    }
    metadata["files"] = OrderedJson::array();
    for (const auto& file : files) {
        metadata["files"].push_back(OrderedJson{
            {"path", rel_string(file.relative_path)},
            {"kind", owned(to_string(file.kind))},
        });
    }
    for (const auto& descriptor : package.stubs.descriptors) {
        if (descriptor.target == PluginStubTarget::kProcessWorker) {
            metadata["capabilities"]["process_worker"] = true;
        }
        if (descriptor.requires_shared_artifacts) {
            metadata["capabilities"]["shared_artifacts"] = true;
        }
    }
    files.insert(files.begin(), GeneratedFile{GeneratedFileKind::kPackageMetadata, "package.json",
                                              metadata.dump()});

    auto validation = validate_generated_files(files);
    if (!validation.ok()) {
        return Result<ApkgPackage>::Error(
            validation_status(validation, "SDK generated files failed validation"));
    }

    std::filesystem::create_directories(package_root, ec);
    if (ec) {
        return Result<ApkgPackage>::Error(
            sdk_status(ErrorCode::kIoError, "failed to create .apkg package root", "package_root",
                       "Choose a writable package directory."));
    }

    std::map<std::string, std::string> digests;
    for (const auto& file : files) {
        const auto path = rel_string(file.relative_path);
        digests[path] = digest_text(file.content);
        auto status = write_generated_file(package_root, file);
        if (!status.ok()) return Result<ApkgPackage>::Error(std::move(status));
    }

    const auto package_hash = package_digest(digests);
    OrderedJson digest_json;
    digest_json["format"] = "openocean.apkg.digests.v1";
    digest_json["package_digest"] = package_hash;
    digest_json["files"] = OrderedJson::object();
    for (const auto& [path, digest] : digests) {
        digest_json["files"][path] = digest;
    }
    const auto digest_content = digest_json.dump();
    auto status = write_text_file(package_root / "digests.json", digest_content);
    if (!status.ok()) return Result<ApkgPackage>::Error(std::move(status));
    files.push_back(GeneratedFile{GeneratedFileKind::kDigestJson, "digests.json", digest_content});

    ApkgPackage built;
    built.package_root = package_root;
    built.manifest = package.manifest();
    built.files = std::move(files);
    built.file_digests = std::move(digests);
    built.package_digest = package_hash;
    built.validation = {};
    return Result<ApkgPackage>::Ok(std::move(built));
}

}  // namespace openocean::plugin
