#include "openocean/project/models.hpp"

#include <set>
#include <utility>

#include "openocean/io/json.hpp"

namespace openocean::project {

namespace {

using Json = nlohmann::json;

[[nodiscard]] Status model_error(ErrorCode code, std::string message, std::string field) {
    return Status::Error(code, std::move(message), "project.models", {}, {}, std::move(field),
                         "Repair or regenerate the project asset through OpenOcean.");
}

[[nodiscard]] bool contains_nul(std::string_view value) noexcept {
    return value.find('\0') != std::string_view::npos;
}

[[nodiscard]] Json reference_json(const AssetReference& reference) {
    Json value{{"asset_id", reference.asset_id.value()}};
    if (reference.expected_type) value["expected_type"] = *reference.expected_type;
    if (reference.pinned_digest) value["pinned_digest"] = *reference.pinned_digest;
    return value;
}

[[nodiscard]] Result<AssetReference> parse_reference(const Json& value) {
    if (!value.is_object() || !value.contains("asset_id") || !value["asset_id"].is_string()) {
        return Result<AssetReference>::Error(
            model_error(ErrorCode::kTypeMismatch, "AssetReference requires a string asset_id",
                        "dependencies.asset_id"));
    }
    auto id = AssetId::parse(value["asset_id"].get<std::string>());
    if (id.is_error()) return Result<AssetReference>::Error(id.status());
    AssetReference reference;
    reference.asset_id = std::move(id).value();
    for (const auto* field : {"expected_type", "pinned_digest"}) {
        if (value.contains(field) && !value[field].is_string()) {
            return Result<AssetReference>::Error(model_error(
                ErrorCode::kTypeMismatch, std::string(field) + " must be a string", field));
        }
    }
    if (value.contains("expected_type"))
        reference.expected_type = value["expected_type"].get<std::string>();
    if (value.contains("pinned_digest"))
        reference.pinned_digest = value["pinned_digest"].get<std::string>();
    auto status = reference.validate();
    if (!status.ok()) return Result<AssetReference>::Error(std::move(status));
    return Result<AssetReference>::Ok(std::move(reference));
}

}  // namespace

Status AssetReference::validate() const {
    if (asset_id.empty())
        return model_error(ErrorCode::kFieldMissing, "AssetReference asset_id is required",
                           "dependencies.asset_id");
    if ((expected_type && (expected_type->empty() || contains_nul(*expected_type))) ||
        (pinned_digest && (pinned_digest->empty() || contains_nul(*pinned_digest)))) {
        return model_error(ErrorCode::kInvalidArgument,
                           "AssetReference contains an empty or NUL value", "dependencies");
    }
    return Status::Ok();
}

Status BlueprintProjectManifest::validate() const {
    if (format != kProjectManifestFormat || (format_version != 1 && format_version != 2)) {
        return model_error(ErrorCode::kSchemaViolation, "Unsupported project manifest format",
                           "format");
    }
    if (project_id.empty())
        return model_error(ErrorCode::kFieldMissing, "Project id is required", "project_id");
    if (name.empty() || contains_nul(name))
        return model_error(ErrorCode::kInvalidArgument, "Project name is empty or contains NUL",
                           "name");
    if (asset_root != "Assets/Blueprints" || registry_path != ".openocean/registry.json") {
        return model_error(ErrorCode::kSchemaViolation,
                           "Project v1 uses the fixed asset and registry layout", "asset_root");
    }
    return Status::Ok();
}

std::string BlueprintProjectManifest::to_json() const {
    Json settings_json = Json::object();
    for (const auto& [key, value] : settings) settings_json[key] = value;
    return Json{{"format", format},
                {"format_version", format_version},
                {"project_id", project_id.value()},
                {"name", name},
                {"asset_root", asset_root},
                {"registry_path", registry_path},
                {"settings", std::move(settings_json)}}
        .dump();
}

Result<BlueprintProjectManifest> BlueprintProjectManifest::from_json(std::string_view text) {
    auto parsed = io::parse_json(text);
    if (!parsed.ok()) return Result<BlueprintProjectManifest>::Error(parsed.status());
    const Json value = parsed.value();
    if (!value.is_object())
        return Result<BlueprintProjectManifest>::Error(
            model_error(ErrorCode::kJsonSyntax, "Project manifest is not valid JSON", "manifest"));
    try {
        BlueprintProjectManifest manifest;
        manifest.format = value.value("format", "");
        manifest.format_version = value.value("format_version", 0U);
        auto id = AssetId::parse(value.value("project_id", ""));
        if (id.is_error()) return Result<BlueprintProjectManifest>::Error(id.status());
        manifest.project_id = std::move(id).value();
        manifest.name = value.value("name", "");
        manifest.asset_root = value.value("asset_root", "");
        manifest.registry_path = value.value("registry_path", "");
        if (!value.contains("settings") || !value["settings"].is_object()) {
            return Result<BlueprintProjectManifest>::Error(model_error(
                ErrorCode::kTypeMismatch, "Manifest settings must be an object", "settings"));
        }
        for (auto it = value["settings"].begin(); it != value["settings"].end(); ++it)
            manifest.settings[it.key()] = it.value();
        auto status = manifest.validate();
        if (!status.ok()) return Result<BlueprintProjectManifest>::Error(std::move(status));
        return Result<BlueprintProjectManifest>::Ok(std::move(manifest));
    } catch (const Json::exception&) {
        return Result<BlueprintProjectManifest>::Error(model_error(
            ErrorCode::kTypeMismatch, "Project manifest field type mismatch", "manifest"));
    }
}

Status BlueprintAsset::validate() const {
    if (format != kBlueprintAssetFormat || format_version != kBlueprintAssetVersion)
        return model_error(ErrorCode::kSchemaViolation, "Unsupported Blueprint asset format",
                           "format");
    if (asset_id.empty())
        return model_error(ErrorCode::kFieldMissing, "Asset id is required", "asset_id");
    if (asset_type != "workflow_blueprint" && asset_type != "function_blueprint" &&
        asset_type != "blueprint_interface") {
        return model_error(ErrorCode::kSchemaViolation, "Unsupported Blueprint language asset type",
                           "asset_type");
    }
    if (display_name.empty() || contains_nul(display_name))
        return model_error(ErrorCode::kInvalidArgument,
                           "Asset display name is empty or contains NUL", "display_name");
    auto document_status = document.validate();
    if (!document_status.ok()) return document_status;
    auto digest = document.compute_content_digest();
    if (digest.is_error()) return digest.status();
    if (digest.value() != document.content_digest)
        return model_error(ErrorCode::kCacheCorrupt, "Blueprint asset document digest mismatch",
                           "document.content_digest");
    auto language_status = language.validate(asset_type);
    if (!language_status.ok()) return language_status;
    std::set<AssetId> seen;
    for (const auto& dependency : dependencies) {
        auto status = dependency.validate();
        if (!status.ok()) return status;
        if (!seen.insert(dependency.asset_id).second)
            return model_error(ErrorCode::kSchemaViolation, "Duplicate Blueprint asset dependency",
                               "dependencies");
    }
    return Status::Ok();
}

std::string BlueprintAsset::to_json() const { return to_json_value().dump(); }
nlohmann::json BlueprintAsset::to_json_value() const {
    Json dependencies_json = Json::array();
    for (const auto& dependency : dependencies)
        dependencies_json.push_back(reference_json(dependency));
    return Json{{"format", format},
                {"format_version", format_version},
                {"asset_id", asset_id.value()},
                {"asset_type", asset_type},
                {"display_name", display_name},
                {"document", document.to_json_value()},
                {"language", language},
                {"dependencies", std::move(dependencies_json)}};
}

Result<BlueprintAsset> BlueprintAsset::from_json(std::string_view text) {
    auto value = io::parse_json(
        text, io::JsonParseOptions{.max_bytes = blueprint::kDefaultMaxBlueprintDocumentBytes});
    if (!value.ok()) return Result<BlueprintAsset>::Error(value.status());
    return from_json_value(value.value());
}
Result<BlueprintAsset> BlueprintAsset::from_json_value(const nlohmann::json& value) {
    if (!value.is_object())
        return Result<BlueprintAsset>::Error(
            model_error(ErrorCode::kJsonSyntax, "Blueprint asset is not valid JSON", "asset"));
    try {
        BlueprintAsset asset;
        asset.format = value.value("format", "");
        const auto source_version = value.value("format_version", 0U);
        if (source_version != 1U && source_version != kBlueprintAssetVersion) {
            return Result<BlueprintAsset>::Error(model_error(ErrorCode::kSchemaViolation,
                                                             "Unsupported Blueprint asset version",
                                                             "format_version"));
        }
        asset.format_version = kBlueprintAssetVersion;
        auto id = AssetId::parse(value.value("asset_id", ""));
        if (id.is_error()) return Result<BlueprintAsset>::Error(id.status());
        asset.asset_id = std::move(id).value();
        asset.asset_type = value.value("asset_type", "");
        if (source_version == 1U && asset.asset_type == "blueprint") {
            asset.asset_type = "workflow_blueprint";
        }
        asset.display_name = value.value("display_name", "");
        if (!value.contains("document") || !value["document"].is_object())
            return Result<BlueprintAsset>::Error(model_error(
                ErrorCode::kFieldMissing, "Blueprint asset document is required", "document"));
        asset.source_document_digest = value["document"].value("content_digest", "");
        auto document = blueprint::BlueprintDocument::from_json_value(value["document"]);
        if (document.is_error()) return Result<BlueprintAsset>::Error(document.status());
        asset.document = std::move(document).value();
        if (value.contains("language")) {
            if (!value["language"].is_object()) {
                return Result<BlueprintAsset>::Error(
                    model_error(ErrorCode::kTypeMismatch,
                                "Blueprint language contract must be an object", "language"));
            }
            asset.language = value["language"].get<blueprint::BlueprintLanguageContract>();
        }
        if (!value.contains("dependencies") || !value["dependencies"].is_array())
            return Result<BlueprintAsset>::Error(
                model_error(ErrorCode::kTypeMismatch, "Blueprint dependencies must be an array",
                            "dependencies"));
        for (const auto& item : value["dependencies"]) {
            auto reference = parse_reference(item);
            if (reference.is_error()) return Result<BlueprintAsset>::Error(reference.status());
            asset.dependencies.push_back(std::move(reference).value());
        }
        auto status = asset.validate();
        if (!status.ok()) return Result<BlueprintAsset>::Error(std::move(status));
        return Result<BlueprintAsset>::Ok(std::move(asset));
    } catch (const Json::exception&) {
        return Result<BlueprintAsset>::Error(
            model_error(ErrorCode::kTypeMismatch, "Blueprint asset field type mismatch", "asset"));
    }
}

}  // namespace openocean::project
