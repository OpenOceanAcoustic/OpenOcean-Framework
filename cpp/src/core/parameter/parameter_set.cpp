#include "openocean/core/parameter/parameter_set.hpp"

#include <algorithm>
#include <stdexcept>

#include "openocean/io/json.hpp"
namespace openocean::core {
void ParameterSet::set(const std::string& key, Value value) {
    if (key.empty()) throw std::invalid_argument("ParameterSet key must not be empty");
    params_.insert_or_assign(key, std::move(value));
    nested_.erase(key);
}
void ParameterSet::set_parameter_set(const std::string& key,
                                     const std::shared_ptr<ParameterSet>& ps) {
    if (key.empty() || !ps) throw std::invalid_argument("ParameterSet key and child must be valid");
    // A detached value copy prevents cycles and mutations through external aliases.
    std::vector<std::pair<const ParameterSet*, std::size_t>> pending{{ps.get(), 1}};
    while (!pending.empty()) {
        auto [node, depth] = pending.back();
        pending.pop_back();
        if (depth >= 64) throw std::invalid_argument("ParameterSet nesting exceeds 64");
        for (const auto& [_, child] : node->nested_) pending.emplace_back(&child, depth + 1);
    }
    auto copy = *ps;
    nested_.insert_or_assign(key, std::move(copy));
    params_.erase(key);
}
const Value* ParameterSet::get(std::string_view key) const noexcept {
    auto it = params_.find(key);
    return it == params_.end() ? nullptr : &it->second;
}
const ParameterSet* ParameterSet::get_parameter_set(std::string_view key) const noexcept {
    auto it = nested_.find(key);
    return it == nested_.end() ? nullptr : &it->second;
}
Value ParameterSet::get_or(std::string_view key, Value fallback) const {
    const auto* value = get(key);
    return value ? *value : std::move(fallback);
}
const Value* ParameterSet::get_path(const std::string& text) const {
    auto parsed = FieldPath::parse_legacy_dot(text);
    if (!parsed.ok()) throw std::invalid_argument(parsed.status().message());
    const auto& segments = parsed.value().segments();
    if (segments.empty()) return nullptr;
    const ParameterSet* current = this;
    for (std::size_t i = 0; i + 1 < segments.size(); ++i) {
        current = current->get_parameter_set(segments[i].key());
        if (!current) return nullptr;
    }
    return current->get(segments.back().key());
}
bool ParameterSet::contains(std::string_view key) const noexcept {
    return params_.contains(key) || nested_.contains(key);
}
std::vector<std::string> ParameterSet::keys() const {
    std::vector<std::string> result;
    result.reserve(size());
    for (const auto& [key, _] : params_) result.push_back(key);
    for (const auto& [key, _] : nested_) result.push_back(key);
    std::sort(result.begin(), result.end());
    return result;
}
bool ParameterSet::erase(const std::string& key) noexcept {
    return params_.erase(key) + nested_.erase(key) > 0;
}
void ParameterSet::clear() noexcept {
    params_.clear();
    nested_.clear();
}
bool ParameterSet::operator==(const ParameterSet& rhs) const noexcept {
    return params_ == rhs.params_ && nested_ == rhs.nested_;
}
nlohmann::json ParameterSet::to_json_object() const {
    auto json = nlohmann::json::object();
    for (const auto& [key, value] : params_) json[key] = value.to_json_object();
    for (const auto& [key, child] : nested_) json[key] = child.to_json_object();
    return json;
}
std::string ParameterSet::to_json() const { return to_json_object().dump(); }
Result<ParameterSet> ParameterSet::from_json_object(const nlohmann::json& root) try {
    io::JsonParseOptions options;
    options.numeric_policy = io::JsonNumericPolicy::kSignedOnly;
    auto checked = io::validate_json(root, options);
    if (!checked.ok()) return Result<ParameterSet>::Error(checked);
    auto decode = [](const auto& self, const nlohmann::json& json) -> ParameterSet {
        if (!json.is_object()) throw std::invalid_argument("ParameterSet requires a JSON object");
        ParameterSet result;
        for (const auto& [key, value] : json.items()) {
            if (key.empty()) throw std::invalid_argument("ParameterSet key must not be empty");
            if (value.is_object() && !value.contains("$openocean.value"))
                result.nested_.emplace(key, self(self, value));
            else {
                auto leaf = Value::from_json_object(value);
                if (!leaf.ok()) throw std::invalid_argument(leaf.status().message());
                result.params_.emplace(key, std::move(leaf).value());
            }
        }
        return result;
    };
    return Result<ParameterSet>::Ok(decode(decode, root));
} catch (const std::exception& e) {
    return Result<ParameterSet>::Error(ErrorCode::kParseError, e.what());
}
Result<ParameterSet> ParameterSet::parse_json(std::string_view text) {
    auto json = io::parse_json(text);
    if (!json.ok()) return Result<ParameterSet>::Error(json.status());
    return from_json_object(json.value());
}
ParameterSet ParameterSet::from_json(std::string_view text) {
    auto result = parse_json(text);
    if (!result.ok()) throw std::invalid_argument(result.status().message());
    return std::move(result).value();
}
Result<nlohmann::json> ParameterSet::read(const FieldPath& path) const try {
    return path.read(to_json_object());
} catch (const std::exception& e) {
    return Result<nlohmann::json>::Error(ErrorCode::kInvalidArgument, e.what());
}
Result<Value> ParameterSet::get_value(const FieldPath& path) const {
    auto json = read(path);
    if (!json.ok()) return Result<Value>::Error(json.status());
    return Value::from_json_object(json.value());
}
Status ParameterSet::assign(const FieldPath& path, nlohmann::json value, bool create_missing) try {
    auto root = to_json_object();
    auto status = path.assign(root, std::move(value), create_missing);
    if (!status.ok()) return status;
    auto parsed = from_json_object(root);
    if (!parsed.ok()) return parsed.status();
    *this = std::move(parsed).value();
    return Status::Ok();
} catch (const std::exception& e) {
    return Status::Error(ErrorCode::kInvalidArgument, e.what());
}
Result<ParameterSet> ParameterSet::parse_legacy_nested_json(std::string_view bytes) try {
    auto root = io::parse_json_or_throw(bytes);
    std::size_t decoded_bytes = bytes.size();
    auto expand = [&](const auto& self, nlohmann::json& value, std::size_t depth) -> void {
        if (depth > 64) throw std::invalid_argument("Legacy ParameterSet depth exceeded");
        if (value.is_string()) {
            const auto& text = value.get_ref<const std::string&>();
            const auto first = text.find_first_not_of(" \t\r\n");
            if (first != std::string::npos && text[first] == '{') {
                decoded_bytes += text.size();
                if (decoded_bytes > 16U * 1024U * 1024U)
                    throw std::invalid_argument("Legacy ParameterSet expansion exceeded");
                auto parsed = io::parse_json_or_throw(text);
                value = std::move(parsed);
            }
        }
        if (value.is_object())
            for (auto& child : value) self(self, child, depth + 1);
    };
    expand(expand, root, 0);
    return from_json_object(root);
} catch (const std::exception& e) {
    return Result<ParameterSet>::Error(ErrorCode::kParseError, e.what());
}
}  // namespace openocean::core
