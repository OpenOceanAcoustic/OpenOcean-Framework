#include <algorithm>
#include <cctype>
#include <nlohmann/json.hpp>
#include <set>
#include <utility>

#include "openocean/io/json.hpp"
#include "openocean/plugin/sdk.hpp"
#include "sdk_diagnostics.hpp"
#include "sdk_files.hpp"

namespace openocean::plugin {
using OrderedJson = nlohmann::ordered_json;
namespace sdk_detail {}
using namespace sdk_detail;

std::string_view to_string(CertificationFaultKind kind) noexcept {
    switch (kind) {
        case CertificationFaultKind::kWorkerCrash:
            return "worker_crash";
        case CertificationFaultKind::kRunTimeout:
            return "run_timeout";
        case CertificationFaultKind::kMalformedJson:
            return "malformed_json";
        case CertificationFaultKind::kRequestIdMismatch:
            return "request_id_mismatch";
        case CertificationFaultKind::kOutputLimit:
            return "output_limit";
        case CertificationFaultKind::kUnknown:
            return "unknown";
    }
    return "unknown";
}

CertificationFaultKind certification_fault_kind_from_string(std::string_view text) noexcept {
    if (text == "worker_crash") return CertificationFaultKind::kWorkerCrash;
    if (text == "run_timeout") return CertificationFaultKind::kRunTimeout;
    if (text == "malformed_json") return CertificationFaultKind::kMalformedJson;
    if (text == "request_id_mismatch") {
        return CertificationFaultKind::kRequestIdMismatch;
    }
    if (text == "output_limit") return CertificationFaultKind::kOutputLimit;
    return CertificationFaultKind::kUnknown;
}

namespace {
Result<OrderedJson> resolve_fixture_payload(const std::optional<OrderedJson>& object,
                                            std::string_view text, OrderedJson fallback) {
    if (object && !text.empty())
        return Result<OrderedJson>::Error(ErrorCode::kInvalidArgument,
                                          "dual fixture payload representation");
    if (object) {
        auto status = io::validate_json(nlohmann::json(*object), {.max_bytes = 64U * 1024U});
        if (!status.ok()) return Result<OrderedJson>::Error(status);
        return Result<OrderedJson>::Ok(*object);
    }
    if (text.empty()) return Result<OrderedJson>::Ok(std::move(fallback));
    auto parsed = io::parse_json(text, {.max_bytes = 64U * 1024U});
    if (!parsed.ok()) return Result<OrderedJson>::Error(parsed.status());
    return Result<OrderedJson>::Ok(std::move(parsed).value());
}
OrderedJson require_fixture_payload(Result<OrderedJson> value) {
    if (!value.ok()) throw std::invalid_argument(value.status().message());
    return std::move(value).value();
}
}  // namespace
Result<OrderedJson> CertificationFaultCase::resolved_payload() const {
    return resolve_fixture_payload(payload, payload_json, OrderedJson::object());
}
Result<OrderedJson> CertificationFaultFixture::resolved_healthy_payload() const {
    return resolve_fixture_payload(healthy_payload, healthy_payload_json,
                                   OrderedJson{{"lhs", 20}, {"rhs", 22}});
}

contracts::ContractValidationResult validate_certification_fault_fixture(
    const CertificationFaultFixture& fixture) {
    contracts::ContractValidationResult result;
    if (fixture.format != kCertificationFaultFixtureFormat) {
        add_error(result, "OO-SDK-CERT-001", "certification fault fixture format is unsupported",
                  "certification_fault_fixture.format",
                  "Use openocean.apkg.certification_fault_fixture.");
    }
    if (fixture.format_version != kCertificationFaultFixtureVersion) {
        add_error(result, "OO-SDK-CERT-002", "certification fault fixture version is unsupported",
                  "certification_fault_fixture.format_version",
                  "Use certification fault fixture version 1.");
    }

    const auto healthy = fixture.resolved_healthy_payload();
    if (!healthy.ok() || !healthy.value().is_object()) {
        add_error(result, "OO-SDK-CERT-003",
                  "healthy recovery payload must be a bounded JSON object",
                  "certification_fault_fixture.healthy_payload",
                  "Declare a JSON object no larger than 64 KiB.");
    }
    if (fixture.cases.empty() || fixture.cases.size() > 32U) {
        add_error(result, "OO-SDK-CERT-004",
                  "certification fault fixture must contain 1 to 32 cases",
                  "certification_fault_fixture.cases",
                  "Declare only fault cases implemented by the candidate worker.");
    }

    std::set<std::string> ids;
    for (std::size_t index = 0; index < fixture.cases.size(); ++index) {
        const auto& fault = fixture.cases[index];
        const auto base = "certification_fault_fixture.cases[" + std::to_string(index) + "]";
        const bool valid_id =
            !fault.id.empty() && fault.id.size() <= 128U && !contains_nul(fault.id) &&
            std::all_of(fault.id.begin(), fault.id.end(), [](unsigned char ch) {
                return std::isalnum(ch) != 0 || ch == '.' || ch == '_' || ch == '-';
            });
        if (!valid_id) {
            add_error(result, "OO-SDK-CERT-005", "certification fault case id is invalid",
                      base + ".id", "Use 1 to 128 ASCII letters, digits, '.', '_' or '-'.");
        } else if (!ids.insert(fault.id).second) {
            add_error(result, "OO-SDK-CERT-006", "certification fault case id is duplicated",
                      base + ".id", "Use a unique stable id for every fault case.");
        }
        if (fault.kind == CertificationFaultKind::kUnknown) {
            add_error(result, "OO-SDK-CERT-007", "certification fault kind is unknown",
                      base + ".kind", "Use a supported certification fault kind.");
        }
        const auto payload = fault.resolved_payload();
        if (!payload.ok() || !payload.value().is_object()) {
            add_error(result, "OO-SDK-CERT-008",
                      "certification fault payload must be a bounded JSON object",
                      base + ".payload", "Declare a JSON object no larger than 64 KiB.");
        }
        if (fault.timeout_ms == 0U || fault.timeout_ms > 60ULL * 1000U) {
            add_error(result, "OO-SDK-CERT-009",
                      "certification fault timeout is outside the allowed range",
                      base + ".timeout_ms", "Use a timeout from 1 to 60000 milliseconds.");
        }
        if (fault.max_message_bytes == 0U || fault.max_message_bytes > 16ULL * 1024ULL * 1024U) {
            add_error(result, "OO-SDK-CERT-010",
                      "certification fault message limit is outside the allowed range",
                      base + ".max_message_bytes", "Use a positive limit no larger than 16 MiB.");
        }
    }
    return result;
}

nlohmann::ordered_json certification_fault_fixture_to_json(
    const CertificationFaultFixture& fixture) {
    OrderedJson value;
    value["format"] = fixture.format;
    value["format_version"] = fixture.format_version;
    value["healthy_payload"] = require_fixture_payload(fixture.resolved_healthy_payload());
    value["cases"] = OrderedJson::array();
    for (const auto& fault : fixture.cases) {
        value["cases"].push_back(OrderedJson{
            {"id", fault.id},
            {"kind", owned(to_string(fault.kind))},
            {"payload", require_fixture_payload(fault.resolved_payload())},
            {"timeout_ms", fault.timeout_ms},
            {"max_message_bytes", fault.max_message_bytes},
        });
    }
    return value;
}

Result<CertificationFaultFixture> certification_fault_fixture_from_json(std::string_view text) {
    auto parsed = io::parse_json(text);
    if (!parsed.ok()) return Result<CertificationFaultFixture>::Error(parsed.status());
    return certification_fault_fixture_from_json_object(std::move(parsed).value());
}

Result<CertificationFaultFixture> certification_fault_fixture_from_json_object(
    const OrderedJson& value) {
    auto status = io::validate_json(nlohmann::json(value));
    if (!status.ok()) return Result<CertificationFaultFixture>::Error(status);
    if (!value.is_object() || !value.contains("cases") || !value.at("cases").is_array()) {
        return Result<CertificationFaultFixture>::Error(sdk_status(
            ErrorCode::kJsonSyntax, "certification fault fixture is not a valid JSON object",
            "certification_fault_fixture", "Regenerate the fixture with the OpenOcean SDK."));
    }

    CertificationFaultFixture fixture;
    try {
        fixture.format = value.value("format", std::string{});
        fixture.format_version = value.value("format_version", 0U);
        if (value.contains("healthy_payload")) {
            fixture.healthy_payload = value.at("healthy_payload");
        } else {
            fixture.healthy_payload = nullptr;
        }
        for (const auto& item : value.at("cases")) {
            if (!item.is_object()) {
                return Result<CertificationFaultFixture>::Error(sdk_status(
                    ErrorCode::kSchemaViolation, "certification fault case must be a JSON object",
                    "certification_fault_fixture.cases",
                    "Regenerate the fixture with the OpenOcean SDK."));
            }
            CertificationFaultCase fault;
            fault.id = item.value("id", std::string{});
            fault.kind = certification_fault_kind_from_string(item.value("kind", std::string{}));
            fault.payload = item.contains("payload") ? item.at("payload") : OrderedJson(nullptr);
            fault.timeout_ms = item.value("timeout_ms", std::uint64_t{0});
            fault.max_message_bytes = item.value("max_message_bytes", std::size_t{0});
            fixture.cases.push_back(std::move(fault));
        }
    } catch (const nlohmann::json::exception& exception) {
        return Result<CertificationFaultFixture>::Error(sdk_status(
            ErrorCode::kSchemaViolation,
            "certification fault fixture field type is invalid: " + std::string(exception.what()),
            "certification_fault_fixture", "Regenerate the fixture with the OpenOcean SDK."));
    }

    const auto validation = validate_certification_fault_fixture(fixture);
    if (!validation.ok()) {
        return Result<CertificationFaultFixture>::Error(
            validation_status(validation, "certification fault fixture failed validation",
                              "certification_fault_fixture"));
    }
    return Result<CertificationFaultFixture>::Ok(std::move(fixture));
}

}  // namespace openocean::plugin
