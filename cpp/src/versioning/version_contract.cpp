#include "openocean/versioning/version_contract.hpp"

#include <algorithm>
#include <charconv>
#include <limits>
#include <sstream>
#include <stdexcept>
#include <string>

#include "openocean/versioning/semantic_version.hpp"

namespace openocean {
namespace versioning {

namespace {

void mark_migration_required(CompatibilityResult& result) noexcept {
    if (result.status == CompatibilityStatus::kCompatible) {
        result.status = CompatibilityStatus::kRequiresMigration;
    }
}

}  // namespace

std::string SemanticVersion::to_string() const {
    std::ostringstream out;
    out << major << '.' << minor << '.' << patch;
    if (!suffix.empty()) out << '-' << suffix;
    if (!build_metadata.empty()) out << '+' << build_metadata;
    return out.str();
}

bool SemanticVersion::operator==(const SemanticVersion& rhs) const noexcept {
    return major == rhs.major && minor == rhs.minor && patch == rhs.patch && suffix == rhs.suffix &&
           build_metadata == rhs.build_metadata;
}

bool SemanticVersion::operator<(const SemanticVersion& rhs) const {
    const auto left = parse_semantic_version_value(to_string());
    const auto right = parse_semantic_version_value(rhs.to_string());
    if (!left.ok()) throw std::invalid_argument(left.status().message());
    if (!right.ok()) throw std::invalid_argument(right.status().message());
    return compare_semantic_version_values(left.value(), right.value()) < 0;
}

Result<SemanticVersion> parse_semantic_version(std::string_view text) noexcept {
    auto parsed = parse_semantic_version_value(text);
    if (!parsed.ok())
        return Result<SemanticVersion>::Error(
            Status::Error(parsed.status().code(), parsed.status().message(), "versioning", {}, {},
                          "version", parsed.status().suggestion()));
    SemanticVersion result;
    result.major = parsed.value().major;
    result.minor = parsed.value().minor;
    result.patch = parsed.value().patch;
    for (const auto& identifier : parsed.value().prerelease) {
        if (!result.suffix.empty()) result.suffix += '.';
        result.suffix += identifier;
    }
    const auto plus = text.find('+');
    if (plus != text.npos) result.build_metadata = text.substr(plus + 1);
    return Result<SemanticVersion>::Ok(std::move(result));
}

Result<int> compare_semantic_versions(std::string_view lhs, std::string_view rhs) noexcept {
    auto left = parse_semantic_version_value(lhs);
    if (!left.ok()) return Result<int>::Error(left.status());
    auto right = parse_semantic_version_value(rhs);
    if (!right.ok()) return Result<int>::Error(right.status());
    return Result<int>::Ok(compare_semantic_version_values(left.value(), right.value()));
}

std::string_view to_string(CompatibilityStatus status) noexcept {
    switch (status) {
        case CompatibilityStatus::kCompatible:
            return "compatible";
        case CompatibilityStatus::kRequiresMigration:
            return "requires_migration";
        case CompatibilityStatus::kIncompatible:
            return "incompatible";
    }
    return "incompatible";
}

bool CompatibilityResult::ok() const noexcept {
    return status != CompatibilityStatus::kIncompatible &&
           std::none_of(diagnostics.begin(), diagnostics.end(), [](const auto& diagnostic) {
               return diagnostic.severity == diagnostics::Severity::kError ||
                      diagnostic.severity == diagnostics::Severity::kFatal;
           });
}

void CompatibilityResult::add_error(std::string code, std::string message, std::string field_path,
                                    std::string suggestion) {
    status = CompatibilityStatus::kIncompatible;
    auto diagnostic = diagnostics::Diagnostic::error(std::move(code), std::move(message));
    diagnostic.field_path = std::move(field_path);
    diagnostic.suggestion = std::move(suggestion);
    diagnostics.push_back(std::move(diagnostic));
}

void CompatibilityResult::add_warning(std::string code, std::string message, std::string field_path,
                                      std::string suggestion) {
    auto diagnostic = diagnostics::Diagnostic::warning(std::move(code), std::move(message));
    diagnostic.field_path = std::move(field_path);
    diagnostic.suggestion = std::move(suggestion);
    diagnostics.push_back(std::move(diagnostic));
}

CompatibilityResult evaluate_compatibility(const CompatibilityRequest& request) noexcept {
    CompatibilityResult result;
    if (request.plugin_id.empty()) {
        result.add_error("OO-VERSION-001", "plugin_id is required for compatibility checks",
                         "plugin_id", "Carry plugin_id from manifest, graph, plan, and snapshot.");
    }
    if (request.current_plugin_version.empty() || request.required_plugin_version.empty()) {
        result.add_error("OO-VERSION-002", "plugin versions are required for compatibility checks",
                         "plugin_version", "Record both current and required plugin versions.");
    }
    if (!request.required_abi_version.empty() &&
        request.current_abi_version != request.required_abi_version) {
        result.add_error("OO-VERSION-003", "ABI versions are incompatible", "abi_version",
                         "Use a compatible plugin build or rerun migration/recompile.");
    }
    if (!result.ok()) return result;

    auto current_plugin = parse_semantic_version(request.current_plugin_version);
    auto required_plugin = parse_semantic_version(request.required_plugin_version);
    if (current_plugin.is_error() || required_plugin.is_error()) {
        result.add_error("OO-VERSION-004", "plugin version is not semantic", "plugin_version",
                         "Use MAJOR.MINOR.PATCH for plugin versions.");
        return result;
    }
    if (current_plugin.value().major != required_plugin.value().major) {
        result.add_error(
            "OO-VERSION-005", "plugin major versions are incompatible", "plugin_version",
            "Install the exact locked major version or register an explicit migration path.");
        return result;
    }
    if (current_plugin.value() != required_plugin.value()) {
        mark_migration_required(result);
        result.add_warning("OO-VERSION-006", "plugin version differs within the same major version",
                           "plugin_version",
                           "Treat this run as requiring compatibility review or migration.");
    }

    const bool has_schema = !request.schema_id.empty() || !request.current_schema_version.empty() ||
                            !request.required_schema_version.empty();
    if (has_schema) {
        if (request.schema_id.empty() || request.current_schema_version.empty() ||
            request.required_schema_version.empty()) {
            result.add_error(
                "OO-VERSION-007", "schema compatibility requires schema_id and both versions",
                "schema_version",
                "Record schema_id, current_schema_version, and required_schema_version together.");
            return result;
        }
        auto current_schema = parse_semantic_version(request.current_schema_version);
        auto required_schema = parse_semantic_version(request.required_schema_version);
        if (current_schema.is_error() || required_schema.is_error()) {
            result.add_error("OO-VERSION-008", "schema version is not semantic", "schema_version",
                             "Use MAJOR.MINOR.PATCH for schema versions.");
            return result;
        }
        if (current_schema.value().major != required_schema.value().major) {
            result.add_error("OO-VERSION-009", "schema major versions are incompatible",
                             "schema_version", "Register an explicit schema migration path.");
            return result;
        }
        if (current_schema.value() != required_schema.value()) {
            mark_migration_required(result);
            result.add_warning(
                "OO-VERSION-010", "schema version differs within the same major version",
                "schema_version", "Run through the schema migration registry before execution.");
        }
    }
    return result;
}

}  // namespace versioning
}  // namespace openocean
