#include "openocean/versioning/semantic_version.hpp"

#include <algorithm>
#include <charconv>
#include <limits>
#include <sstream>
#include <stdexcept>
#include <tuple>

namespace openocean::versioning {
namespace {
Status failure(std::string message) {
    return Status::Error(ErrorCode::kInvalidArgument, std::move(message), "versioning.requirement",
                         {}, {}, "version_constraint",
                         "Use full SemVer exact, ^, ~, or whitespace-separated comparators.");
}
void require(bool condition, std::string message) {
    if (!condition) throw std::invalid_argument(std::move(message));
}
bool numeric(std::string_view value) {
    return !value.empty() &&
           std::all_of(value.begin(), value.end(), [](char c) { return c >= '0' && c <= '9'; });
}
std::vector<std::string> identifiers(std::string_view value, bool prerelease) {
    std::vector<std::string> result;
    while (true) {
        const auto dot = value.find('.');
        const auto part = value.substr(0, dot);
        require(!part.empty() && std::all_of(part.begin(), part.end(),
                                             [](char c) {
                                                 return (c >= 'a' && c <= 'z') ||
                                                        (c >= 'A' && c <= 'Z') ||
                                                        (c >= '0' && c <= '9') || c == '-';
                                             }),
                "invalid SemVer identifier");
        require(!prerelease || !numeric(part) || part.size() == 1 || part.front() != '0',
                "numeric prerelease identifier has a leading zero");
        result.emplace_back(part);
        if (dot == std::string_view::npos) break;
        value.remove_prefix(dot + 1);
    }
    return result;
}
std::uint64_t component(std::string_view value) {
    require(numeric(value) && (value.size() == 1 || value.front() != '0'),
            "SemVer components must be unsigned decimal without leading zeros");
    std::uint64_t result = 0;
    const auto parsed = std::from_chars(value.data(), value.data() + value.size(), result);
    require(parsed.ec == std::errc{} && parsed.ptr == value.data() + value.size(),
            "SemVer component overflows uint64");
    return result;
}
void increment(std::uint64_t& number) {
    require(number < std::numeric_limits<std::uint64_t>::max(), "SemVer upper bound overflows");
    ++number;
}
std::string_view trim(std::string_view value) {
    while (!value.empty() && (value.front() == ' ' || value.front() == '\t'))
        value.remove_prefix(1);
    while (!value.empty() && (value.back() == ' ' || value.back() == '\t')) value.remove_suffix(1);
    return value;
}
}  // namespace
Result<SemanticVersionValue> parse_semantic_version_value(std::string_view version) try {
    require(!version.empty() && version.size() <= 256, "invalid SemVer length");
    SemanticVersionValue result;
    result.identity = version;
    const auto plus = version.find('+');
    if (plus != std::string_view::npos) {
        (void)identifiers(version.substr(plus + 1), false);
        version = version.substr(0, plus);
    }
    const auto dash = version.find('-');
    if (dash != std::string_view::npos) {
        result.prerelease = identifiers(version.substr(dash + 1), true);
        version = version.substr(0, dash);
    }
    const auto first = version.find('.');
    require(first != std::string_view::npos, "full SemVer requires major.minor.patch");
    const auto second = version.find('.', first + 1);
    require(
        second != std::string_view::npos && version.find('.', second + 1) == std::string_view::npos,
        "full SemVer requires exactly three numeric components");
    result.major = component(version.substr(0, first));
    result.minor = component(version.substr(first + 1, second - first - 1));
    result.patch = component(version.substr(second + 1));
    return Result<SemanticVersionValue>::Ok(std::move(result));
} catch (const std::exception& e) {
    return Result<SemanticVersionValue>::Error(failure(e.what()));
}

int compare_semantic_version_values(const SemanticVersionValue& lhs,
                                    const SemanticVersionValue& rhs) {
    const auto left = std::tie(lhs.major, lhs.minor, lhs.patch);
    const auto right = std::tie(rhs.major, rhs.minor, rhs.patch);
    if (left != right) return left < right ? -1 : 1;
    if (lhs.prerelease.empty() != rhs.prerelease.empty()) return lhs.prerelease.empty() ? 1 : -1;
    const auto count = std::min(lhs.prerelease.size(), rhs.prerelease.size());
    for (std::size_t index = 0; index < count; ++index) {
        const auto& a = lhs.prerelease[index];
        const auto& b = rhs.prerelease[index];
        if (a == b) continue;
        const bool an = numeric(a), bn = numeric(b);
        if (an != bn) return an ? -1 : 1;
        if (an && a.size() != b.size()) return a.size() < b.size() ? -1 : 1;
        return a < b ? -1 : 1;
    }
    if (lhs.prerelease.size() == rhs.prerelease.size()) return 0;
    return lhs.prerelease.size() < rhs.prerelease.size() ? -1 : 1;
}

bool VersionRequirement::matches(const SemanticVersionValue& candidate) const {
    if (!exact_identity.empty() && candidate.identity != exact_identity) return false;
    if (!candidate.prerelease.empty() &&
        std::none_of(prerelease_admissions.begin(), prerelease_admissions.end(),
                     [&](const auto& admitted) {
                         return std::tie(admitted.major, admitted.minor, admitted.patch) ==
                                std::tie(candidate.major, candidate.minor, candidate.patch);
                     }))
        return false;
    for (const auto& comparator : comparators) {
        const auto comparison = compare_semantic_version_values(candidate, comparator.version);
        const auto& operation = comparator.operation;
        if ((operation == VersionComparison::kEqual && comparison != 0) ||
            (operation == VersionComparison::kGreaterEqual && comparison < 0) ||
            (operation == VersionComparison::kGreater && comparison <= 0) ||
            (operation == VersionComparison::kLessEqual && comparison > 0) ||
            (operation == VersionComparison::kLess && comparison >= 0))
            return false;
    }
    return true;
}

Result<VersionRequirement> parse_version_requirement(std::string_view text) try {
    text = trim(text);
    require(!text.empty() && text.size() <= 2048, "empty or oversized version constraint");
    VersionRequirement result;
    const bool caret = text.front() == '^', tilde = text.front() == '~';
    if (caret || tilde) {
        const auto base = parse_semantic_version_value(trim(text.substr(1)));
        if (!base.ok()) return Result<VersionRequirement>::Error(base.status());
        auto upper = base.value();
        upper.prerelease.clear();
        if (tilde) {
            increment(upper.minor);
            upper.patch = 0;
        } else if (upper.major != 0) {
            increment(upper.major);
            upper.minor = 0;
            upper.patch = 0;
        } else if (upper.minor != 0) {
            increment(upper.minor);
            upper.patch = 0;
        } else
            increment(upper.patch);
        result.comparators = {{VersionComparison::kGreaterEqual, base.value()},
                              {VersionComparison::kLess, upper}};
        if (!base.value().prerelease.empty()) result.prerelease_admissions.push_back(base.value());
        return Result<VersionRequirement>::Ok(std::move(result));
    }
    std::istringstream stream{std::string(text)};
    std::string token;
    while (stream >> token) {
        require(result.comparators.size() < 32, "too many version comparators");
        std::size_t offset = 0;
        while (offset < token.size() &&
               (token[offset] == '=' || token[offset] == '<' || token[offset] == '>'))
            ++offset;
        auto operation = token.substr(0, offset);
        const bool bare = operation.empty();
        if (bare) operation = "=";
        require(operation == "=" || operation == ">=" || operation == "<=" || operation == ">" ||
                    operation == "<",
                "unsupported version comparator");
        auto version_text = token.substr(offset);
        if (version_text.empty())
            require(static_cast<bool>(stream >> version_text), "missing comparator version");
        auto parsed = parse_semantic_version_value(version_text);
        if (!parsed.ok()) return Result<VersionRequirement>::Error(parsed.status());
        if (operation == "=") {
            require(
                result.exact_identity.empty() || result.exact_identity == parsed.value().identity,
                "conflicting exact versions in one constraint");
            result.exact_identity = parsed.value().identity;
        }
        if (!parsed.value().prerelease.empty())
            result.prerelease_admissions.push_back(parsed.value());
        const auto kind = operation == "="    ? VersionComparison::kEqual
                          : operation == ">=" ? VersionComparison::kGreaterEqual
                          : operation == ">"  ? VersionComparison::kGreater
                          : operation == "<=" ? VersionComparison::kLessEqual
                                              : VersionComparison::kLess;
        result.comparators.push_back({kind, std::move(parsed).value()});
    }
    require(!result.comparators.empty(), "empty comparator conjunction");
    return Result<VersionRequirement>::Ok(std::move(result));
} catch (const std::exception& e) {
    return Result<VersionRequirement>::Error(failure(e.what()));
}
}  // namespace openocean::versioning
