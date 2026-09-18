#include "openocean/contracts/artifact_ref.hpp"

#include <nlohmann/json.hpp>
#include <sstream>

#include "openocean/io/json.hpp"

namespace openocean::contracts {

namespace {

void require_non_empty(ContractValidationResult& result, const std::string& value, std::string code,
                       std::string field_path, std::string suggestion) {
    if (value.empty()) {
        const auto message = "artifact reference requires " + field_path;
        result.add_error(std::move(code), message, std::move(field_path), std::move(suggestion));
    }
}

nlohmann::json diagnostic_to_json(const diagnostics::Diagnostic& diagnostic) {
    nlohmann::json j;
    j["severity"] = static_cast<int>(diagnostic.severity);
    j["code"] = diagnostic.code;
    j["message"] = diagnostic.message;
    j["run_id"] = diagnostic.run_id;
    j["node_id"] = diagnostic.node_id;
    j["pin_id"] = diagnostic.pin_id;
    j["field_path"] = diagnostic.field_path;
    j["suggestion"] = diagnostic.suggestion;
    j["asset_id"] = diagnostic.asset_id;
    j["call_site_path"] = diagnostic.call_site_path;
    return j;
}

diagnostics::Diagnostic diagnostic_from_json(const nlohmann::json& j) {
    auto diagnostic = diagnostics::Diagnostic::error(j.value("code", ""), j.value("message", ""));
    diagnostic.run_id = j.value("run_id", "");
    diagnostic.node_id = j.value("node_id", "");
    diagnostic.pin_id = j.value("pin_id", "");
    diagnostic.field_path = j.value("field_path", "");
    diagnostic.suggestion = j.value("suggestion", "");
    diagnostic.asset_id = j.value("asset_id", "");
    diagnostic.call_site_path = j.value("call_site_path", "");
    return diagnostic;
}

}  // namespace

ContractValidationResult ArtifactRef::validate() const {
    ContractValidationResult result;
    require_non_empty(result, artifact_id, "OO-CONTRACT-ARTIFACT-001", "artifact_id",
                      "Assign an artifact id before crossing node boundaries.");
    require_non_empty(result, schema_id, "OO-CONTRACT-ARTIFACT-002", "schema_id",
                      "Payloads without schema_id cannot be connected.");
    require_non_empty(result, schema_version, "OO-CONTRACT-ARTIFACT-003", "schema_version",
                      "Schema version must participate in cache and snapshot facts.");
    require_non_empty(result, digest, "OO-CONTRACT-ARTIFACT-004", "digest",
                      "Compute a stable artifact digest.");
    require_non_empty(result, media_type, "OO-CONTRACT-ARTIFACT-005", "media_type",
                      "Declare the payload media type.");
    require_non_empty(result, artifact_uri, "OO-CONTRACT-ARTIFACT-006", "artifact_uri",
                      "Write large payloads as artifacts and pass references.");
    require_non_empty(result, producer_plugin_id, "OO-CONTRACT-ARTIFACT-007", "producer_plugin_id",
                      "Record the producer plugin for audit.");
    require_non_empty(result, producer_node_id, "OO-CONTRACT-ARTIFACT-008", "producer_node_id",
                      "Record the producer node for provenance.");
    require_non_empty(result, producer_plugin_version, "OO-CONTRACT-ARTIFACT-009",
                      "producer_plugin_version",
                      "Record producer plugin version for reproducibility.");
    if (size_bytes == 0) {
        result.add_error("OO-CONTRACT-ARTIFACT-011", "artifact size must be greater than zero",
                         "size_bytes", "Record the persisted artifact size.");
    }
    return result;
}

std::string ArtifactRef::to_json() const { return to_json_object().dump(); }
nlohmann::json ArtifactRef::to_json_object() const {
    nlohmann::json j;
    j["artifact_id"] = artifact_id;
    j["schema_id"] = schema_id;
    j["schema_version"] = schema_version;
    j["media_type"] = media_type;
    j["artifact_uri"] = artifact_uri;
    j["digest"] = digest;
    j["size_bytes"] = size_bytes;
    j["producer_node_id"] = producer_node_id;
    j["producer_plugin_id"] = producer_plugin_id;
    j["producer_plugin_version"] = producer_plugin_version;
    return j;
}

Result<ArtifactRef> ArtifactRef::from_json(std::string_view text) {
    auto value = io::parse_json(text);
    if (!value.ok()) return Result<ArtifactRef>::Error(value.status());
    return from_json_object(value.value());
}
Result<ArtifactRef> ArtifactRef::from_json_object(const nlohmann::json& j) try {
    auto status = io::validate_json(j);
    if (!status.ok()) return Result<ArtifactRef>::Error(status);
    if (j.is_discarded() || !j.is_object()) {
        return Result<ArtifactRef>::Error(ErrorCode::kParseError,
                                          "artifact reference json is invalid");
    }
    if (const auto size = j.find("size_bytes");
        size != j.end() && (!size->is_number_integer() ||
                            (!size->is_number_unsigned() && size->get<std::int64_t>() < 0))) {
        return Result<ArtifactRef>::Error(Status::Error(
            ErrorCode::kTypeMismatch, "artifact size_bytes must be an unsigned integer",
            "contracts.artifact_ref", {}, {}, "size_bytes",
            "Provide an exact non-negative byte count."));
    }
    ArtifactRef ref;
    ref.artifact_id = j.value("artifact_id", "");
    ref.schema_id = j.value("schema_id", "");
    ref.schema_version = j.value("schema_version", "");
    ref.media_type = j.value("media_type", "");
    ref.artifact_uri = j.value("artifact_uri", "");
    ref.digest = j.value("digest", "");
    ref.size_bytes = j.value("size_bytes", std::uint64_t{0});
    ref.producer_node_id = j.value("producer_node_id", "");
    ref.producer_plugin_id = j.value("producer_plugin_id", "");
    ref.producer_plugin_version = j.value("producer_plugin_version", "");
    return Result<ArtifactRef>::Ok(std::move(ref));
} catch (const nlohmann::json::exception& error) {
    return Result<ArtifactRef>::Error(Status::Error(ErrorCode::kTypeMismatch, error.what(),
                                                    "contracts.artifact_ref", {}, {}, "artifact",
                                                    "Use the declared ArtifactRef JSON types."));
}

bool ArtifactRef::operator==(const ArtifactRef& rhs) const noexcept {
    return artifact_id == rhs.artifact_id && schema_id == rhs.schema_id &&
           schema_version == rhs.schema_version && media_type == rhs.media_type &&
           artifact_uri == rhs.artifact_uri && digest == rhs.digest &&
           size_bytes == rhs.size_bytes && producer_node_id == rhs.producer_node_id &&
           producer_plugin_id == rhs.producer_plugin_id &&
           producer_plugin_version == rhs.producer_plugin_version;
}

std::string_view to_string(AuditStatus status) noexcept {
    switch (status) {
        case AuditStatus::kPassed:
            return "passed";
        case AuditStatus::kFailed:
            return "failed";
        case AuditStatus::kUnavailable:
            return "unavailable";
        case AuditStatus::kUnknown:
            return "unknown";
    }
    return "unknown";
}

AuditStatus audit_status_from_string(std::string_view text) noexcept {
    if (text == "passed") return AuditStatus::kPassed;
    if (text == "failed") return AuditStatus::kFailed;
    if (text == "unavailable") return AuditStatus::kUnavailable;
    return AuditStatus::kUnknown;
}

AuditReport AuditReport::trace_passed(ArtifactRef artifact) {
    AuditReport report;
    report.artifact = std::move(artifact);
    report.trace_status = AuditStatus::kPassed;
    report.semantic_status = AuditStatus::kUnavailable;
    return report;
}

std::map<std::string, std::string> AuditReport::to_snapshot_attributes(
    std::string_view prefix) const {
    const std::string p(prefix);
    std::map<std::string, std::string> attrs;
    attrs[p + ".trace_audit"] = std::string(to_string(trace_status));
    attrs[p + ".semantic_audit"] = std::string(to_string(semantic_status));
    attrs[p + ".artifact_id"] = artifact.artifact_id;
    attrs[p + ".schema_id"] = artifact.schema_id;
    attrs[p + ".schema_version"] = artifact.schema_version;
    attrs[p + ".media_type"] = artifact.media_type;
    attrs[p + ".artifact_uri"] = artifact.artifact_uri;
    attrs[p + ".digest"] = artifact.digest;
    attrs[p + ".size_bytes"] = std::to_string(artifact.size_bytes);
    attrs[p + ".producer_node_id"] = artifact.producer_node_id;
    attrs[p + ".producer_plugin_id"] = artifact.producer_plugin_id;
    attrs[p + ".producer_plugin_version"] = artifact.producer_plugin_version;
    return attrs;
}

std::string AuditReport::to_json() const { return to_json_object().dump(); }
nlohmann::json AuditReport::to_json_object() const {
    nlohmann::json j;
    j["artifact"] = artifact.to_json_object();
    j["trace_status"] = std::string(to_string(trace_status));
    j["semantic_status"] = std::string(to_string(semantic_status));
    j["diagnostics"] = nlohmann::json::array();
    for (const auto& diagnostic : diagnostics) {
        j["diagnostics"].push_back(diagnostic_to_json(diagnostic));
    }
    return j;
}

Result<AuditReport> AuditReport::from_json(std::string_view text) {
    auto value = io::parse_json(text);
    if (!value.ok()) return Result<AuditReport>::Error(value.status());
    return from_json_object(value.value());
}
Result<AuditReport> AuditReport::from_json_object(const nlohmann::json& j) try {
    auto status = io::validate_json(j);
    if (!status.ok()) return Result<AuditReport>::Error(status);
    if (j.is_discarded() || !j.is_object()) {
        return Result<AuditReport>::Error(ErrorCode::kParseError, "audit report json is invalid");
    }
    AuditReport report;
    if (auto it = j.find("artifact"); it != j.end()) {
        auto artifact_result = ArtifactRef::from_json_object(*it);
        if (artifact_result.is_error()) return Result<AuditReport>::Error(artifact_result.status());
        report.artifact = std::move(artifact_result).value();
    }
    report.trace_status = audit_status_from_string(j.value("trace_status", ""));
    report.semantic_status = audit_status_from_string(j.value("semantic_status", ""));
    if (auto it = j.find("diagnostics"); it != j.end()) {
        if (!it->is_array())
            return Result<AuditReport>::Error(ErrorCode::kTypeMismatch,
                                              "audit diagnostics must be an array");
        for (const auto& item : *it) {
            if (!item.is_object())
                return Result<AuditReport>::Error(ErrorCode::kTypeMismatch,
                                                  "each audit diagnostic must be an object");
            report.diagnostics.push_back(diagnostic_from_json(item));
        }
    }
    return Result<AuditReport>::Ok(std::move(report));
} catch (const nlohmann::json::exception& error) {
    return Result<AuditReport>::Error(
        Status::Error(ErrorCode::kTypeMismatch, error.what(), "contracts.audit_report", {}, {},
                      "audit_report", "Use the declared audit JSON types."));
}

bool AuditReport::operator==(const AuditReport& rhs) const noexcept {
    if (!(artifact == rhs.artifact) || trace_status != rhs.trace_status ||
        semantic_status != rhs.semantic_status || diagnostics.size() != rhs.diagnostics.size()) {
        return false;
    }
    for (std::size_t i = 0; i < diagnostics.size(); ++i) {
        if (diagnostics[i].code != rhs.diagnostics[i].code ||
            diagnostics[i].message != rhs.diagnostics[i].message) {
            return false;
        }
    }
    return true;
}

}  // namespace openocean::contracts
