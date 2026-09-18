#include <filesystem>
#include <map>
#include <nlohmann/json.hpp>
#include <system_error>
#include <utility>

#include "openocean/io/json.hpp"
#include "openocean/plugin/sdk.hpp"
#include "openocean/wire/stable_abi.hpp"
#include "sdk_archive.hpp"
#include "sdk_diagnostics.hpp"
#include "sdk_files.hpp"

namespace openocean::plugin {
using OrderedJson = nlohmann::ordered_json;
namespace sdk_detail {}
using namespace sdk_detail;

namespace sdk_detail {
[[nodiscard]] GeneratedFileKind generated_file_kind_from_string(std::string_view value) noexcept {
    for (const auto kind :
         {GeneratedFileKind::kPackageMetadata,   GeneratedFileKind::kPackageSpec,
          GeneratedFileKind::kManifestJson,      GeneratedFileKind::kSchemaJson,
          GeneratedFileKind::kInterfaceJson,     GeneratedFileKind::kEditorJson,
          GeneratedFileKind::kEditorYaml,        GeneratedFileKind::kCppStub,
          GeneratedFileKind::kPythonStub,        GeneratedFileKind::kCommandStub,
          GeneratedFileKind::kProcessWorkerStub, GeneratedFileKind::kRuntimeBinary,
          GeneratedFileKind::kSampleGraph,       GeneratedFileKind::kSamplePayload,
          GeneratedFileKind::kDeveloperLog,      GeneratedFileKind::kLicense,
          GeneratedFileKind::kDigestJson,        GeneratedFileKind::kBlueprintAsset,
          GeneratedFileKind::kDependencyLock,    GeneratedFileKind::kBundledPackage}) {
        if (to_string(kind) == value) return kind;
    }
    return GeneratedFileKind::kUnknown;
}
}  // namespace sdk_detail

Result<ApkgPackage> inspect_apkg_package(const std::filesystem::path& package_root) try {
    std::error_code ec;
    if (std::filesystem::is_regular_file(package_root, ec) && !ec) {
        auto extracted = extract_apkg_archive(package_root);
        if (extracted.is_error()) {
            return Result<ApkgPackage>::Error(extracted.status());
        }
        const auto staging = std::move(extracted).value();
        auto result = inspect_apkg_package(staging);
        std::filesystem::remove_all(staging, ec);
        if (result.ok()) result.value().package_root = package_root;
        return result;
    }
    if (!std::filesystem::exists(package_root, ec) ||
        !std::filesystem::is_directory(package_root, ec) || ec) {
        return Result<ApkgPackage>::Error(
            sdk_status(ErrorCode::kFileNotFound, ".apkg package root does not exist",
                       "package_root", "Pass a generated .apkg directory package."));
    }

    auto package_text = read_text_file(package_root / "package.json", "package.json");
    if (package_text.is_error()) return Result<ApkgPackage>::Error(package_text.status());
    auto manifest_text = read_text_file(package_root / "manifest.json", "manifest.json");
    if (manifest_text.is_error()) return Result<ApkgPackage>::Error(manifest_text.status());
    auto digests_text = read_text_file(package_root / "digests.json", "digests.json");
    if (digests_text.is_error()) return Result<ApkgPackage>::Error(digests_text.status());

    auto parsed_package_json = io::parse_json(package_text.value());
    if (!parsed_package_json.ok()) return Result<ApkgPackage>::Error(parsed_package_json.status());
    const OrderedJson package_json = std::move(parsed_package_json).value();
    if (!package_json.is_object() ||
        package_json.value("format", "") != "openocean.apkg.directory.v1") {
        return Result<ApkgPackage>::Error(
            sdk_status(ErrorCode::kJsonSyntax, ".apkg package metadata is invalid", "package.json",
                       "Regenerate package.json with the SDK builder."));
    }
    auto parsed_digest_json = io::parse_json(digests_text.value());
    if (!parsed_digest_json.ok()) return Result<ApkgPackage>::Error(parsed_digest_json.status());
    const OrderedJson digest_json = std::move(parsed_digest_json).value();
    if (!digest_json.is_object() ||
        digest_json.value("format", "") != "openocean.apkg.digests.v1" ||
        !digest_json.contains("files") || !digest_json["files"].is_object()) {
        return Result<ApkgPackage>::Error(
            sdk_status(ErrorCode::kJsonSyntax, ".apkg digest metadata is invalid", "digests.json",
                       "Regenerate digests.json with the SDK builder."));
    }

    std::map<std::string, std::string> digests;
    std::vector<GeneratedFile> files;
    std::map<std::string, GeneratedFileKind> declared_kinds;
    if (package_json.contains("files") && package_json["files"].is_array()) {
        for (const auto& entry : package_json["files"]) {
            if (!entry.is_object())
                return Result<ApkgPackage>::Error(ErrorCode::kTypeMismatch,
                                                  "APKG file metadata entry must be an object");
            const auto path = entry.value("path", std::string{});
            const auto kind = generated_file_kind_from_string(entry.value("kind", std::string{}));
            if (path.empty() || kind == GeneratedFileKind::kUnknown ||
                !declared_kinds.emplace(path, kind).second) {
                return Result<ApkgPackage>::Error(sdk_status(
                    ErrorCode::kCacheCorrupt, ".apkg file kind metadata is invalid or duplicated",
                    "package.json.files", "Rebuild the package with the official builder."));
            }
        }
    }
    constexpr std::size_t content_budget = 2ULL * 1024ULL * 1024ULL * 1024ULL;
    std::size_t content_bytes = 0;
    for (auto it = digest_json["files"].begin(); it != digest_json["files"].end(); ++it) {
        const std::filesystem::path rel = it.key();
        if (unsafe_relative_path(rel) || !it.value().is_string()) {
            return Result<ApkgPackage>::Error(
                sdk_status(ErrorCode::kInvalidArgument, ".apkg digest entry is unsafe",
                           "digests.json.files." + it.key(),
                           "Use relative text file paths inside package digests."));
        }
        const auto expected = it.value().get<std::string>();
        auto file_text = read_text_file(package_root / rel, "digests.json.files." + it.key(),
                                        content_budget - content_bytes);
        if (file_text.is_error()) return Result<ApkgPackage>::Error(file_text.status());
        const auto actual = digest_text(file_text.value());
        if (actual != expected) {
            return Result<ApkgPackage>::Error(
                sdk_status(ErrorCode::kCacheCorrupt, ".apkg file digest mismatch",
                           "digests.json.files." + it.key(),
                           "Rebuild the .apkg package before installing it."));
        }
        content_bytes += file_text.value().size();
        GeneratedFile file;
        if (rel == "package.json") {
            file.kind = GeneratedFileKind::kPackageMetadata;
        } else {
            const auto kind_it = declared_kinds.find(it.key());
            if (kind_it == declared_kinds.end()) {
                return Result<ApkgPackage>::Error(sdk_status(
                    ErrorCode::kCacheCorrupt, ".apkg digest file is missing declared kind metadata",
                    "package.json.files", "Rebuild the package with the official builder."));
            }
            file.kind = kind_it->second;
        }
        file.relative_path = rel;
        file.content = std::move(file_text).value();
        files.push_back(std::move(file));
        digests[it.key()] = expected;
    }

    files.push_back(GeneratedFile{GeneratedFileKind::kDigestJson, "digests.json",
                                  std::move(digests_text).value()});

    const auto expected_package_digest = digest_json.value("package_digest", std::string{});
    const auto actual_package_digest = package_digest(digests);
    if (expected_package_digest.empty() || expected_package_digest != actual_package_digest) {
        return Result<ApkgPackage>::Error(sdk_status(
            ErrorCode::kCacheCorrupt, ".apkg package digest mismatch",
            "digests.json.package_digest", "Rebuild the .apkg package before installing it."));
    }

    auto parsed_manifest = PluginManifest::parse_json(manifest_text.value());
    if (!parsed_manifest.ok()) return Result<ApkgPackage>::Error(parsed_manifest.status());
    auto manifest = std::move(parsed_manifest).value();
    PluginManifestValidator validator;
    if (!validator.validate(manifest).ok()) {
        return Result<ApkgPackage>::Error(
            sdk_status(ErrorCode::kPluginError, ".apkg manifest failed validation", "manifest.json",
                       "Fix the plugin manifest before installing the package."));
    }

    if (package_json.value("stable_abi_version", "") != wire::kStableAbiVersion ||
        package_json.value("payload_encoding", "") != wire::kStablePayloadEncoding) {
        return Result<ApkgPackage>::Error(sdk_status(
            ErrorCode::kPluginVersionMismatch, ".apkg stable ABI metadata is unsupported",
            "package.json.stable_abi_version",
            "Rebuild the package with OpenOcean stable ABI v1 metadata."));
    }
    const auto interfaces_it = package_json.find("interfaces");
    if (interfaces_it == package_json.end() || !interfaces_it->is_array() ||
        interfaces_it->empty()) {
        return Result<ApkgPackage>::Error(sdk_status(
            ErrorCode::kFieldMissing, ".apkg package is missing stable interface metadata",
            "package.json.interfaces",
            "Regenerate the package so every payload schema has an interface hash."));
    }
    for (std::size_t i = 0; i < interfaces_it->size(); ++i) {
        const auto& entry = (*interfaces_it)[i];
        const auto field_path = "package.json.interfaces[" + std::to_string(i) + "]";
        if (!entry.is_object()) {
            return Result<ApkgPackage>::Error(sdk_status(
                ErrorCode::kTypeMismatch, ".apkg interface entry must be an object", field_path,
                "Use schema_id/schema_version/interface_hash/path for interface entries."));
        }
        const auto path = entry.value("path", std::string{});
        const auto schema_id = entry.value("schema_id", std::string{});
        const auto schema_version = entry.value("schema_version", std::string{});
        const auto interface_hash = entry.value("interface_hash", std::string{});
        if (path.empty() || schema_id.empty() || schema_version.empty() || interface_hash.empty()) {
            return Result<ApkgPackage>::Error(sdk_status(
                ErrorCode::kFieldMissing, ".apkg interface entry is incomplete", field_path,
                "Record schema id, version, interface hash, and interface file path."));
        }
        const std::filesystem::path rel = path;
        if (unsafe_relative_path(rel) || digests.find(path) == digests.end()) {
            return Result<ApkgPackage>::Error(
                sdk_status(ErrorCode::kInvalidArgument,
                           ".apkg interface path is not covered by digests", field_path + ".path",
                           "Only reference generated interface files inside the package."));
        }
        auto interface_text = read_text_file(package_root / rel, field_path + ".path");
        if (interface_text.is_error()) {
            return Result<ApkgPackage>::Error(interface_text.status());
        }
        auto parsed_interface_json = io::parse_json(interface_text.value());
        if (!parsed_interface_json.ok())
            return Result<ApkgPackage>::Error(parsed_interface_json.status());
        const OrderedJson interface_json = std::move(parsed_interface_json).value();
        if (!interface_json.is_object() ||
            interface_json.value("format", "") != "openocean.stable_interface.v1" ||
            interface_json.value("stable_abi_version", "") != wire::kStableAbiVersion ||
            interface_json.value("payload_encoding", "") != wire::kStablePayloadEncoding ||
            interface_json.value("schema_id", "") != schema_id ||
            interface_json.value("schema_version", "") != schema_version ||
            interface_json.value("interface_hash", "") != interface_hash ||
            !interface_json.contains("canonical_schema") ||
            !interface_json["canonical_schema"].is_object()) {
            return Result<ApkgPackage>::Error(
                sdk_status(ErrorCode::kPluginVersionMismatch,
                           ".apkg interface metadata does not match package index", field_path,
                           "Rebuild the package from the same interface_bind declaration."));
        }
    }

    ApkgPackage inspected;
    inspected.package_root = package_root;
    inspected.manifest = std::move(manifest);
    inspected.files = std::move(files);
    inspected.file_digests = std::move(digests);
    inspected.package_digest = actual_package_digest;
    return Result<ApkgPackage>::Ok(std::move(inspected));
} catch (const std::exception& error) {
    return Result<ApkgPackage>::Error(ErrorCode::kJsonSyntax,
                                      std::string("invalid APKG metadata: ") + error.what());
}

}  // namespace openocean::plugin
