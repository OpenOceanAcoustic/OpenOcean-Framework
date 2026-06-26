#include "openocean/versioning/version_contract.hpp"

#include <algorithm>
#include <charconv>
#include <limits>
#include <sstream>
#include <string>

namespace openocean {
namespace versioning {

namespace {

[[nodiscard]] bool is_digit(char ch) noexcept {
    return ch >= '0' && ch <= '9';
}

[[nodiscard]] Result<std::uint64_t> parse_uint(std::string_view text,
                                               std::string_view field) noexcept {
    if (text.empty()) {
        return Result<std::uint64_t>::Error(Status::Error(
            ErrorCode::kInvalidArgument,
            "semantic version numeric component is empty",
            "versioning",
            {},
            {},
            std::string(field),
            "Use MAJOR.MINOR.PATCH with non-empty numeric components."));
    }
    std::uint64_t value = 0;
    const auto* first = text.data();
    const auto* last = text.data() + text.size();
    const auto parsed = std::from_chars(first, last, value);
    if (parsed.ec != std::errc{} || parsed.ptr != last) {
        return Result<std::uint64_t>::Error(Status::Error(
            ErrorCode::kInvalidArgument,
            "semantic version numeric component is invalid",
            "versioning",
            {},
            {},
            std::string(field),
            "Use only decimal digits in MAJOR, MINOR, and PATCH."));
    }
    return Result<std::uint64_t>::Ok(value);
}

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
    return out.str();
}

bool SemanticVersion::operator==(const SemanticVersion& rhs) const noexcept {
    return major == rhs.major && minor == rhs.minor && patch == rhs.patch && suffix == rhs.suffix;
}

bool SemanticVersion::operator<(const SemanticVersion& rhs) const noexcept {
    if (major != rhs.major) return major < rhs.major;
    if (minor != rhs.minor) return minor < rhs.minor;
    if (patch != rhs.patch) return patch < rhs.patch;
    return suffix < rhs.suffix;
}

Result<SemanticVersion> parse_semantic_version(std::string_view text) noexcept {
    if (text.empty()) {
        return Result<SemanticVersion>::Error(Status::Error(
            ErrorCode::kInvalidArgument,
            "semantic version is empty",
            "versioning",
            {},
            {},
            "version",
            "Use MAJOR.MINOR.PATCH, for example 1.2.3."));
    }
    if (text.find('\0') != std::string_view::npos) {
        return Result<SemanticVersion>::Error(Status::Error(
            ErrorCode::kInvalidArgument,
            "semantic version contains NUL",
            "versioning",
            {},
            {},
            "version",
            "Use text-safe version strings."));
    }

    const auto suffix_pos = text.find('-');
    const auto core = text.substr(0, suffix_pos);
    const auto suffix = suffix_pos == std::string_view::npos
        ? std::string_view{}
        : text.substr(suffix_pos + 1);
    if (core.empty() || suffix_pos == text.size() - 1) {
        return Result<SemanticVersion>::Error(Status::Error(
            ErrorCode::kInvalidArgument,
            "semantic version has an invalid suffix",
            "versioning",
            {},
            {},
            "version",
            "Use MAJOR.MINOR.PATCH or MAJOR.MINOR.PATCH-suffix."));
    }

    std::vector<std::string_view> parts;
    std::size_t start = 0;
    while (start <= core.size()) {
        const auto dot = core.find('.', start);
        parts.push_back(core.substr(start, dot == std::string_view::npos ? dot : dot - start));
        if (dot == std::string_view::npos) break;
        start = dot + 1;
    }
    if (parts.size() != 3 ||
        std::any_of(parts.begin(), parts.end(), [](std::string_view part) {
            return part.empty() || !std::all_of(part.begin(), part.end(), is_digit);
        })) {
        return Result<SemanticVersion>::Error(Status::Error(
            ErrorCode::kInvalidArgument,
            "semantic version must be MAJOR.MINOR.PATCH",
            "versioning",
            {},
            {},
            "version",
            "Provide exactly three decimal numeric components."));
    }

    auto major = parse_uint(parts[0], "version.major");
    if (major.is_error()) return Result<SemanticVersion>::Error(major.status());
    auto minor = parse_uint(parts[1], "version.minor");
    if (minor.is_error()) return Result<SemanticVersion>::Error(minor.status());
    auto patch = parse_uint(parts[2], "version.patch");
    if (patch.is_error()) return Result<SemanticVersion>::Error(patch.status());

    SemanticVersion version;
    version.major = major.value();
    version.minor = minor.value();
    version.patch = patch.value();
    version.suffix = std::string(suffix);
    return Result<SemanticVersion>::Ok(std::move(version));
}

Result<int> compare_semantic_versions(std::string_view lhs, std::string_view rhs) noexcept {
    auto left = parse_semantic_version(lhs);
    if (left.is_error()) return Result<int>::Error(left.status());
    auto right = parse_semantic_version(rhs);
    if (right.is_error()) return Result<int>::Error(right.status());
    if (left.value() == right.value()) return Result<int>::Ok(0);
    return Result<int>::Ok(left.value() < right.value() ? -1 : 1);
}

std::string_view to_string(CompatibilityStatus status) noexcept {
    switch (status) {
        case CompatibilityStatus::kCompatible: return "compatible";
        case CompatibilityStatus::kRequiresMigration: return "requires_migration";
        case CompatibilityStatus::kIncompatible: return "incompatible";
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

void CompatibilityResult::add_error(std::string code,
                                    std::string message,
                                    std::string field_path,
                                    std::string suggestion) {
    status = CompatibilityStatus::kIncompatible;
    auto diagnostic = diagnostics::Diagnostic::error(std::move(code), std::move(message));
    diagnostic.field_path = std::move(field_path);
    diagnostic.suggestion = std::move(suggestion);
    diagnostics.push_back(std::move(diagnostic));
}

void CompatibilityResult::add_warning(std::string code,
                                      std::string message,
                                      std::string field_path,
                                      std::string suggestion) {
    auto diagnostic = diagnostics::Diagnostic::warning(std::move(code), std::move(message));
    diagnostic.field_path = std::move(field_path);
    diagnostic.suggestion = std::move(suggestion);
    diagnostics.push_back(std::move(diagnostic));
}

CompatibilityResult evaluate_compatibility(const CompatibilityRequest& request) noexcept {
    CompatibilityResult result;
    if (request.plugin_id.empty()) {
        result.add_error("OO-VERSION-001",
                         "plugin_id is required for compatibility checks",
                         "plugin_id",
                         "Carry plugin_id from manifest, graph, plan, and snapshot.");
    }
    if (request.current_plugin_version.empty() || request.required_plugin_version.empty()) {
        result.add_error("OO-VERSION-002",
                         "plugin versions are required for compatibility checks",
                         "plugin_version",
                         "Record both current and required plugin versions.");
    }
    if (!request.required_abi_version.empty() &&
        request.current_abi_version != request.required_abi_version) {
        result.add_error("OO-VERSION-003",
                         "ABI versions are incompatible",
                         "abi_version",
                         "Use a compatible plugin build or rerun migration/recompile.");
    }
    if (!result.ok()) return result;

    auto current_plugin = parse_semantic_version(request.current_plugin_version);
    auto required_plugin = parse_semantic_version(request.required_plugin_version);
    if (current_plugin.is_error() || required_plugin.is_error()) {
        result.add_error("OO-VERSION-004",
                         "plugin version is not semantic",
                         "plugin_version",
                         "Use MAJOR.MINOR.PATCH for plugin versions.");
        return result;
    }
    if (current_plugin.value().major != required_plugin.value().major) {
        result.add_error("OO-VERSION-005",
                         "plugin major versions are incompatible",
                         "plugin_version",
                         "Install the exact locked major version or register an explicit migration path.");
        return result;
    }
    if (current_plugin.value() != required_plugin.value()) {
        mark_migration_required(result);
        result.add_warning("OO-VERSION-006",
                           "plugin version differs within the same major version",
                           "plugin_version",
                           "Treat this run as requiring compatibility review or migration.");
    }

    const bool has_schema = !request.schema_id.empty() ||
                            !request.current_schema_version.empty() ||
                            !request.required_schema_version.empty();
    if (has_schema) {
        if (request.schema_id.empty() ||
            request.current_schema_version.empty() ||
            request.required_schema_version.empty()) {
            result.add_error("OO-VERSION-007",
                             "schema compatibility requires schema_id and both versions",
                             "schema_version",
                             "Record schema_id, current_schema_version, and required_schema_version together.");
            return result;
        }
        auto current_schema = parse_semantic_version(request.current_schema_version);
        auto required_schema = parse_semantic_version(request.required_schema_version);
        if (current_schema.is_error() || required_schema.is_error()) {
            result.add_error("OO-VERSION-008",
                             "schema version is not semantic",
                             "schema_version",
                             "Use MAJOR.MINOR.PATCH for schema versions.");
            return result;
        }
        if (current_schema.value().major != required_schema.value().major) {
            result.add_error("OO-VERSION-009",
                             "schema major versions are incompatible",
                             "schema_version",
                             "Register an explicit schema migration path.");
            return result;
        }
        if (current_schema.value() != required_schema.value()) {
            mark_migration_required(result);
            result.add_warning("OO-VERSION-010",
                               "schema version differs within the same major version",
                               "schema_version",
                               "Run through the schema migration registry before execution.");
        }
    }
    return result;
}

}  // namespace versioning
}  // namespace openocean
