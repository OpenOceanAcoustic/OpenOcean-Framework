/// @file parameter_set.cpp — ParameterSet 实现（M01，透明哈希）。
#include "openocean/core/parameter/parameter_set.hpp"

#include <memory>
#include <stdexcept>

#include "openocean/core/value/json_value_detail.hpp"

namespace openocean {
namespace core {

void ParameterSet::set(const std::string& key, Value value) {
    if (!key.empty()) params_[key] = std::move(value);
}

void ParameterSet::set_parameter_set(const std::string& key,
                                     const std::shared_ptr<ParameterSet>& ps) {
    if (key.empty() || !ps) return;
    // 嵌套存储为 JSON 字符串
    params_[key] = Value::from_string(ps->to_json());
}

const Value* ParameterSet::get(std::string_view key) const noexcept {
    auto it = params_.find(key);
    return (it != params_.end()) ? &it->second : nullptr;
}

Value ParameterSet::get_or(std::string_view key, Value default_value) const {
    auto* v = get(key);
    return v ? Value(*v) : std::move(default_value);
}

const Value* ParameterSet::get_path(const std::string& dot_path) const {
    if (dot_path.empty()) return nullptr;
    static thread_local ParameterSet nested_storage;
    const ParameterSet* current = this;
    const std::string_view path(dot_path);
    std::size_t offset = 0;
    while (true) {
        const auto dot = path.find('.', offset);
        if (dot == std::string_view::npos) return current->get(path.substr(offset));
        const auto* value = current->get(path.substr(offset, dot - offset));
        if (value == nullptr) return nullptr;
        const auto* nested_json = value->as_string();
        if (nested_json == nullptr) return nullptr;
        const auto first = nested_json->find_first_not_of(" \t\r\n");
        if (first == std::string::npos || (*nested_json)[first] != '{') return nullptr;
        // Parse fully before replacing storage that may own nested_json.
        auto parsed = ParameterSet::from_json(*nested_json);
        nested_storage = std::move(parsed);
        current = &nested_storage;
        offset = dot + 1;
    }
}

bool ParameterSet::contains(std::string_view key) const noexcept {
    return params_.find(key) != params_.end();
}

std::vector<std::string> ParameterSet::keys() const {
    std::vector<std::string> r;
    r.reserve(params_.size());
    for (auto& [k, _] : params_) r.push_back(k);
    return r;
}

bool ParameterSet::erase(const std::string& key) noexcept { return params_.erase(key) > 0; }
void ParameterSet::clear() noexcept { params_.clear(); }

bool ParameterSet::operator==(const ParameterSet& rhs) const noexcept {
    return params_ == rhs.params_;
}

std::string ParameterSet::to_json() const {
    auto json = nlohmann::json::object();
    for (const auto& [key, value] : params_) json[key] = detail::parse_value_json(value.to_json());
    return json.dump();
}

Result<ParameterSet> ParameterSet::parse_json(std::string_view input) {
    try {
        const auto json = detail::parse_value_json(input);
        if (!json.is_object()) throw std::invalid_argument("ParameterSet requires a JSON object");
        ParameterSet result;
        for (const auto& [key, value] : json.items()) {
            if (key.empty()) throw std::invalid_argument("ParameterSet key must not be empty");
            result.set(key, Value::from_json(value.dump()));
        }
        return Result<ParameterSet>::Ok(std::move(result));
    } catch (const std::exception& error) {
        return Result<ParameterSet>::Error(ErrorCode::kParseError, error.what());
    }
}

ParameterSet ParameterSet::from_json(std::string_view json) {
    auto result = parse_json(json);
    if (!result.ok()) throw std::invalid_argument(result.status().message());
    return std::move(result).value();
}

}  // namespace core
}  // namespace openocean
