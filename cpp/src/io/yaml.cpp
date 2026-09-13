#include "openocean/io/yaml.hpp"

#include <yaml-cpp/yaml.h>

#include <cerrno>
#include <cmath>
#include <cstdint>
#include <exception>
#include <optional>
#include <stdexcept>
#include <cstdlib>
#include <string>

#include <algorithm>

#include <iterator>

namespace openocean::io {
namespace {

std::optional<std::int64_t> parse_integer_literal(const std::string& text) noexcept {
    if (text.empty()) return std::nullopt;
    std::size_t index = 0;
    if (text[index] == '+' || text[index] == '-') {
        ++index;
        if (index == text.size()) return std::nullopt;
    }
    for (; index < text.size(); ++index) {
        if (text[index] < '0' || text[index] > '9') return std::nullopt;
    }
    errno = 0;
    char* end = nullptr;
    const auto value = std::strtoll(text.c_str(), &end, 10);
    if (errno == ERANGE || end == text.c_str() || *end != '\0') return std::nullopt;
    return static_cast<std::int64_t>(value);
}

std::optional<double> parse_float_literal(const std::string& text) noexcept {
    if (text.empty()) return std::nullopt;
    if (text.find('.') == std::string::npos &&
        text.find('e') == std::string::npos &&
        text.find('E') == std::string::npos) {
        return std::nullopt;
    }
    errno = 0;
    char* end = nullptr;
    const double value = std::strtod(text.c_str(), &end);
    if (errno == ERANGE || end == text.c_str() || *end != '\0' || !std::isfinite(value)) {
        return std::nullopt;
    }
    return value;
}

nlohmann::json yaml_scalar_to_json(const YAML::Node& node) {
    const auto& scalar = node.Scalar();
    if (auto integer = parse_integer_literal(scalar)) return *integer;
    if (auto real = parse_float_literal(scalar)) return *real;
    if (scalar == "true" || scalar == "True" || scalar == "TRUE") return true;
    if (scalar == "false" || scalar == "False" || scalar == "FALSE") return false;
    return scalar;
}

nlohmann::json yaml_node_to_json(const YAML::Node& node) {
    if (!node || node.IsNull()) {
        return nullptr;
    }
    if (node.IsScalar()) {
        return yaml_scalar_to_json(node);
    }
    if (node.IsSequence()) {
        auto array = nlohmann::json::array();
        std::transform(node.begin(), node.end(), std::back_inserter(array),
            [](const auto& item) { return yaml_node_to_json(item); });
        return array;
    }
    if (node.IsMap()) {
        auto object = nlohmann::json::object();
        for (const auto& item : node) {
            if (!item.first.IsScalar()) {
                throw std::runtime_error("YAML map keys must be scalars");
            }
            object[item.first.as<std::string>()] = yaml_node_to_json(item.second);
        }
        return object;
    }
    return nullptr;
}

void emit_json_as_yaml(YAML::Emitter& emitter, const nlohmann::json& json) {
    if (json.is_null()) {
        emitter << YAML::Null;
        return;
    }
    if (json.is_boolean()) {
        emitter << json.get<bool>();
        return;
    }
    if (json.is_number_integer()) {
        emitter << json.get<std::int64_t>();
        return;
    }
    if (json.is_number_unsigned()) {
        emitter << json.get<std::uint64_t>();
        return;
    }
    if (json.is_number_float()) {
        emitter << json.get<double>();
        return;
    }
    if (json.is_string()) {
        emitter << YAML::DoubleQuoted << json.get<std::string>();
        return;
    }
    if (json.is_array()) {
        emitter << YAML::BeginSeq;
        for (const auto& item : json) {
            emit_json_as_yaml(emitter, item);
        }
        emitter << YAML::EndSeq;
        return;
    }
    if (json.is_object()) {
        emitter << YAML::BeginMap;
        for (auto it = json.begin(); it != json.end(); ++it) {
            emitter << YAML::Key << YAML::DoubleQuoted << it.key();
            emitter << YAML::Value;
            emit_json_as_yaml(emitter, it.value());
        }
        emitter << YAML::EndMap;
        return;
    }
    throw std::runtime_error("unsupported JSON value for YAML conversion");
}

Status yaml_error_status(ErrorCode code, std::string message) {
    return Status::Error(code,
                         std::move(message),
                         "io/yaml",
                         {},
                         {},
                         "yaml",
                         "Use valid YAML with scalar map keys.");
}

}  // namespace

Result<nlohmann::json> yaml_to_json(std::string_view yaml_text) noexcept {
    try {
        auto root = YAML::Load(std::string(yaml_text));
        return Result<nlohmann::json>::Ok(yaml_node_to_json(root));
    } catch (const YAML::Exception& ex) {
        return Result<nlohmann::json>::Error(
            yaml_error_status(ErrorCode::kYamlSyntax,
                              std::string("YAML parse failed: ") + ex.what()));
    } catch (const std::exception& ex) {
        return Result<nlohmann::json>::Error(
            yaml_error_status(ErrorCode::kInvalidArgument,
                              std::string("YAML conversion failed: ") + ex.what()));
    } catch (...) {
        return Result<nlohmann::json>::Error(
            yaml_error_status(ErrorCode::kUnknown, "YAML conversion failed"));
    }
}

Result<std::string> json_to_yaml(const nlohmann::json& json) noexcept {
    try {
        YAML::Emitter emitter;
        emit_json_as_yaml(emitter, json);
        if (!emitter.good()) {
            return Result<std::string>::Error(
                yaml_error_status(ErrorCode::kInvalidArgument,
                                  std::string("YAML emit failed: ") + emitter.GetLastError()));
        }
        return Result<std::string>::Ok(std::string(emitter.c_str()));
    } catch (const YAML::Exception& ex) {
        return Result<std::string>::Error(
            yaml_error_status(ErrorCode::kInvalidArgument,
                              std::string("YAML emit failed: ") + ex.what()));
    } catch (const std::exception& ex) {
        return Result<std::string>::Error(
            yaml_error_status(ErrorCode::kInvalidArgument,
                              std::string("YAML conversion failed: ") + ex.what()));
    } catch (...) {
        return Result<std::string>::Error(
            yaml_error_status(ErrorCode::kUnknown, "YAML conversion failed"));
    }
}

}  // namespace openocean::io
