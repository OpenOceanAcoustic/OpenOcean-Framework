#include "openocean/io/yaml.hpp"

#include <yaml-cpp/eventhandler.h>
#include <yaml-cpp/parser.h>
#include <yaml-cpp/yaml.h>

#include <algorithm>
#include <cerrno>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <exception>
#include <iterator>
#include <limits>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <unordered_map>

#include "openocean/io/json.hpp"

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
    if (text.find('.') == std::string::npos && text.find('e') == std::string::npos &&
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

nlohmann::json scalar_value(const std::string& scalar, const std::string& tag,
                            JsonNumericPolicy numeric_policy) {
    if (tag == "!" || tag == "tag:yaml.org,2002:str") return scalar;
    const bool implicit = tag.empty() || tag == "?";
    if (!implicit && tag != "tag:yaml.org,2002:int" && tag != "tag:yaml.org,2002:float" &&
        tag != "tag:yaml.org,2002:bool" && tag != "tag:yaml.org,2002:null")
        throw std::invalid_argument("Unsupported YAML scalar tag: " + tag);
    if (implicit || tag == "tag:yaml.org,2002:int") {
        if (auto integer = parse_integer_literal(scalar)) return *integer;
        if (numeric_policy == JsonNumericPolicy::kSignedAndUnsigned && !scalar.empty() &&
            scalar.front() != '-') {
            auto text = std::string_view(scalar);
            if (text.front() == '+') text.remove_prefix(1);
            std::uint64_t integer = 0;
            auto parsed = std::from_chars(text.data(), text.data() + text.size(), integer);
            if (parsed.ec == std::errc{} && parsed.ptr == text.data() + text.size()) return integer;
        }
    }
    if (implicit || tag == "tag:yaml.org,2002:float") {
        if (auto real = parse_float_literal(scalar)) return *real;
        if (tag == "tag:yaml.org,2002:float" && parse_integer_literal(scalar))
            return static_cast<double>(*parse_integer_literal(scalar));
    }
    if (implicit || tag == "tag:yaml.org,2002:bool") {
        if (scalar == "true" || scalar == "True" || scalar == "TRUE") return true;
        if (scalar == "false" || scalar == "False" || scalar == "FALSE") return false;
    }
    if (tag == "tag:yaml.org,2002:null") {
        if (scalar.empty() || scalar == "null" || scalar == "Null" || scalar == "NULL" ||
            scalar == "~")
            return nullptr;
    }
    if (scalar == ".inf" || scalar == ".Inf" || scalar == ".INF" || scalar == "-.inf" ||
        scalar == "+.inf" || scalar == ".nan" || scalar == ".NaN" || scalar == ".NAN")
        throw std::invalid_argument("Nonfinite YAML number");
    if (!implicit) throw std::invalid_argument("Invalid explicitly tagged YAML scalar");
    // Plain numeric-looking values must not silently turn into strings on overflow.
    if (!scalar.empty() && (scalar.front() == '-' || scalar.front() == '+' ||
                            (scalar.front() >= '0' && scalar.front() <= '9'))) {
        bool numeric = scalar.find_first_not_of("0123456789+-.eE") == std::string::npos;
        if (numeric)
            throw std::invalid_argument("YAML numeric value outside supported finite range");
    }
    return scalar;
}

// Event conversion enforces budgets before YAML builds a recursive node graph.
// Completed anchors may be reused; references to active anchors are cycles.
class JsonEvents final : public YAML::EventHandler {
public:
    explicit JsonEvents(JsonParseOptions opts) : options(opts) {}
    nlohmann::json result;
    void OnDocumentStart(const YAML::Mark&) override {}
    void OnDocumentEnd() override {}
    void OnNull(const YAML::Mark&, YAML::anchor_t anchor) override { append(nullptr, anchor); }
    void OnAlias(const YAML::Mark&, YAML::anchor_t anchor) override {
        auto it = anchors.find(anchor);
        if (it == anchors.end()) throw std::invalid_argument("Cyclic or unresolved YAML alias");
        append(it->second, 0);
    }
    void OnScalar(const YAML::Mark&, const std::string& tag, YAML::anchor_t anchor,
                  const std::string& value) override {
        if (!frames.empty() && frames.back().value.is_object() && !frames.back().has_key) {
            if (tag != "!" && tag != "?" && !tag.empty() && tag != "tag:yaml.org,2002:str")
                throw std::invalid_argument("YAML object keys must be strings");
            append(value, anchor);
        } else
            append(scalar_value(value, tag, options.numeric_policy), anchor);
    }
    void OnSequenceStart(const YAML::Mark&, const std::string& tag, YAML::anchor_t anchor,
                         YAML::EmitterStyle::value) override {
        start(false, tag, anchor);
    }
    void OnSequenceEnd() override { finish(); }
    void OnMapStart(const YAML::Mark&, const std::string& tag, YAML::anchor_t anchor,
                    YAML::EmitterStyle::value) override {
        start(true, tag, anchor);
    }
    void OnMapEnd() override { finish(); }

private:
    struct Frame {
        nlohmann::json value;
        YAML::anchor_t anchor;
        std::string key;
        bool has_key = false;
    };
    JsonParseOptions options;
    std::vector<Frame> frames;
    std::unordered_map<YAML::anchor_t, nlohmann::json> anchors;
    std::size_t nodes = 0, bytes = 0;
    void account(const nlohmann::json& root, std::size_t depth) {
        std::vector<std::pair<const nlohmann::json*, std::size_t>> todo{{&root, depth}};
        while (!todo.empty()) {
            auto [v, d] = todo.back();
            todo.pop_back();
            if (++nodes > options.max_nodes)
                throw std::invalid_argument("YAML expansion node budget exceeded");
            if (v->is_string()) bytes += v->get_ref<const std::string&>().size();
            if (v->is_structured()) {
                if (d >= options.max_depth)
                    throw std::invalid_argument("YAML expansion depth exceeded");
                for (auto it = v->begin(); it != v->end(); ++it) {
                    if (v->is_object()) {
                        ++nodes;
                        bytes += it.key().size();
                    }
                    todo.emplace_back(&it.value(), d + 1);
                }
            }
            if (bytes > options.max_bytes || nodes > options.max_nodes)
                throw std::invalid_argument("YAML expansion budget exceeded");
        }
    }
    void start(bool object, const std::string& tag, YAML::anchor_t anchor) {
        if (frames.size() >= options.max_depth)
            throw std::invalid_argument("YAML depth budget exceeded");
        if (!frames.empty() && frames.back().value.is_object() && !frames.back().has_key)
            throw std::invalid_argument("YAML map keys must be scalar strings");
        if (!tag.empty() && tag != "?" && tag != "!" &&
            tag != (object ? "tag:yaml.org,2002:map" : "tag:yaml.org,2002:seq"))
            throw std::invalid_argument("Unsupported YAML container tag");
        if (++nodes > options.max_nodes) throw std::invalid_argument("YAML node budget exceeded");
        frames.push_back(
            {object ? nlohmann::json::object() : nlohmann::json::array(), anchor, {}, false});
    }
    void finish() {
        auto frame = std::move(frames.back());
        frames.pop_back();
        if (frame.has_key) throw std::invalid_argument("YAML map value missing");
        attach(std::move(frame.value), frame.anchor);
    }
    void append(nlohmann::json value, YAML::anchor_t anchor) {
        account(value, frames.size());
        attach(std::move(value), anchor);
    }
    void attach(nlohmann::json value, YAML::anchor_t anchor) {
        if (anchor) {
            // Anchor retention is charged independently of the output tree.
            account(value, frames.size());
            anchors.emplace(anchor, value);
        }
        if (frames.empty()) {
            result = std::move(value);
            return;
        }
        auto& frame = frames.back();
        if (frame.value.is_array()) {
            frame.value.push_back(std::move(value));
            return;
        }
        if (!frame.has_key) {
            if (!value.is_string()) throw std::invalid_argument("YAML object key must be a string");
            frame.key = value.get<std::string>();
            if (frame.value.contains(frame.key))
                throw std::invalid_argument("Duplicate YAML object member");
            frame.has_key = true;
        } else {
            frame.value[frame.key] = std::move(value);
            frame.has_key = false;
        }
    }
};

void emit_json_as_yaml(YAML::Emitter& emitter, const nlohmann::json& json) {
    if (json.is_null()) {
        emitter << YAML::Null;
        return;
    }
    if (json.is_boolean()) {
        emitter << json.get<bool>();
        return;
    }
    if (json.is_number_integer() && !json.is_number_unsigned()) {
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
    return Status::Error(code, std::move(message), "io/yaml", {}, {}, "yaml",
                         "Use valid YAML with scalar map keys.");
}

}  // namespace

Result<nlohmann::json> yaml_to_json(std::string_view yaml_text, JsonParseOptions options) {
    try {
        if (options.max_bytes == 0 || options.max_depth == 0 || options.max_nodes == 0 ||
            yaml_text.size() > options.max_bytes)
            throw std::invalid_argument("Invalid YAML budgets or input byte limit exceeded");
        std::istringstream stream{std::string(yaml_text)};
        YAML::Parser parser(stream);
        JsonEvents events(options);
        if (!parser.HandleNextDocument(events)) return Result<nlohmann::json>::Ok(nullptr);
        if (parser) throw std::invalid_argument("Expected exactly one YAML document");
        return Result<nlohmann::json>::Ok(std::move(events.result));
    } catch (const YAML::Exception& ex) {
        return Result<nlohmann::json>::Error(yaml_error_status(
            ErrorCode::kYamlSyntax, std::string("YAML parse failed: ") + ex.what()));
    } catch (const std::exception& ex) {
        return Result<nlohmann::json>::Error(yaml_error_status(
            ErrorCode::kInvalidArgument, std::string("YAML conversion failed: ") + ex.what()));
    } catch (...) {
        return Result<nlohmann::json>::Error(
            yaml_error_status(ErrorCode::kUnknown, "YAML conversion failed"));
    }
}

Result<std::string> json_to_yaml(const nlohmann::json& json) {
    try {
        auto validation = validate_json(json);
        if (!validation.ok()) return Result<std::string>::Error(validation);
        YAML::Emitter emitter;
        emitter.SetDoublePrecision(std::numeric_limits<double>::max_digits10);
        emit_json_as_yaml(emitter, json);
        if (!emitter.good()) {
            return Result<std::string>::Error(
                yaml_error_status(ErrorCode::kInvalidArgument,
                                  std::string("YAML emit failed: ") + emitter.GetLastError()));
        }
        return Result<std::string>::Ok(std::string(emitter.c_str()));
    } catch (const YAML::Exception& ex) {
        return Result<std::string>::Error(yaml_error_status(
            ErrorCode::kInvalidArgument, std::string("YAML emit failed: ") + ex.what()));
    } catch (const std::exception& ex) {
        return Result<std::string>::Error(yaml_error_status(
            ErrorCode::kInvalidArgument, std::string("YAML conversion failed: ") + ex.what()));
    } catch (...) {
        return Result<std::string>::Error(
            yaml_error_status(ErrorCode::kUnknown, "YAML conversion failed"));
    }
}

}  // namespace openocean::io
