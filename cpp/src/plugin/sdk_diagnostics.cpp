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

namespace openocean::plugin {
using OrderedJson = nlohmann::ordered_json;
namespace sdk_detail {}
using namespace sdk_detail;

namespace sdk_detail {
[[nodiscard]] std::string owned(std::string_view value) { return std::string(value); }
[[nodiscard]] Status sdk_status(ErrorCode code, std::string message, std::string field_path,
                                std::string suggestion) {
    return Status::Error(code, std::move(message), "plugin.sdk", {}, {}, std::move(field_path),
                         std::move(suggestion));
}
[[nodiscard]] Status validation_status(const contracts::ContractValidationResult& validation,
                                       std::string message,
                                       std::string fallback_field) {
    std::string field = std::move(fallback_field);
    std::string suggestion = "Inspect SDK validation diagnostics.";
    if (!validation.diagnostics.empty()) {
        field = validation.diagnostics.front().field_path;
        suggestion = validation.diagnostics.front().suggestion;
        if (!validation.diagnostics.front().message.empty()) {
            message += ": " + validation.diagnostics.front().message;
        }
    }
    return sdk_status(ErrorCode::kInvalidArgument, std::move(message), std::move(field),
                      std::move(suggestion));
}
void add_error(contracts::ContractValidationResult& result, std::string code, std::string message,
               std::string field_path, std::string suggestion) {
    result.add_error(std::move(code), std::move(message), std::move(field_path),
                     std::move(suggestion));
}
}  // namespace sdk_detail

}  // namespace openocean::plugin
