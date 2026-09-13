/// @file parameter_set.cpp — ParameterSet 实现（M01，透明哈希）。
#include "openocean/core/parameter/parameter_set.hpp"
#include <memory>
#include <sstream>

namespace openocean { namespace core {

void ParameterSet::set(const std::string& key, Value value) { if (!key.empty()) params_[key] = std::move(value); }

void ParameterSet::set_parameter_set(const std::string& key, const std::shared_ptr<ParameterSet>& ps) {
    if (key.empty() || !ps) return;
    // 嵌套存储为 JSON 字符串
    params_[key] = Value::from_string(ps->to_json());
}

const Value* ParameterSet::get(std::string_view key) const noexcept {
    auto it = params_.find(key); return (it != params_.end()) ? &it->second : nullptr;
}

Value ParameterSet::get_or(std::string_view key, Value default_value) const noexcept {
    auto* v = get(key); return v ? Value(*v) : std::move(default_value);
}

const Value* ParameterSet::get_path(const std::string& dot_path) const noexcept {
    if (dot_path.empty()) return nullptr;
    auto dot = dot_path.find('.');
    if (dot == std::string::npos) {
        return get(dot_path);
    }
    // P1 修复：递归路径查询
    std::string_view first_segment(dot_path.data(), dot);
    auto* first_val = get(first_segment);
    if (!first_val) return nullptr;

    // 第一段存在且有后续路径 → 尝试嵌套 ParameterSet
    std::string remainder(dot_path.substr(dot + 1));
    if (first_val->type() == ValueType::kString) {
        const auto* json_str = first_val->as_string();
        if (json_str && json_str->size() > 2 && (*json_str)[0] == '{') {
            // 将 JSON 字符串内联解析为 ParameterSet 进行递归
            auto nested = ParameterSet::from_json(*json_str);
            // 先将嵌套参数集扁平化存储到临时对象，再从临时对象查询
            static thread_local ParameterSet tls_nested;
            tls_nested = std::move(nested);
            return tls_nested.get_path(remainder);
        }
    }
    return nullptr;
}

bool ParameterSet::contains(std::string_view key) const noexcept { return params_.find(key) != params_.end(); }

std::vector<std::string> ParameterSet::keys() const {
    std::vector<std::string> r; r.reserve(params_.size());
    for (auto& [k,_] : params_) r.push_back(k);
    return r;
}

bool ParameterSet::erase(const std::string& key) noexcept { return params_.erase(key) > 0; }
void ParameterSet::clear() noexcept { params_.clear(); }

bool ParameterSet::operator==(const ParameterSet& rhs) const noexcept { return params_ == rhs.params_; }

std::string ParameterSet::to_json() const {
    std::ostringstream oss; oss << "{"; bool first=true;
    for (auto& [k,v] : params_) { if (!first) oss<<","; oss<<"\""<<k<<"\":"<<v.to_json(); first=false; }
    oss << "}"; return oss.str();
}

ParameterSet ParameterSet::from_json(std::string_view json) noexcept {
    ParameterSet ps; if (json.empty()||json[0]!='{') return ps;
    std::size_t pos=1;
    while (pos<json.size()&&json[pos]!='}') {
        while (pos<json.size()&&(json[pos]==' '||json[pos]=='\n'||json[pos]=='\t'||json[pos]==',')) ++pos;
        if (pos>=json.size()||json[pos]=='}') break;
        if (json[pos]!='"') break;
        auto ke=json.find('"',pos+1); if (ke==std::string_view::npos) break;
        std::string key(json.substr(pos+1,ke-pos-1));
        auto colon=json.find(':',ke+1); if (colon==std::string_view::npos) break;
        auto vs=json.find_first_not_of(" \t\n",colon+1); if (vs==std::string_view::npos) break;
        auto ve=json.find_first_of(",}",vs); if (ve==std::string_view::npos) break;
        ps.set(key, Value::from_json(json.substr(vs,ve-vs)));
        pos=ve;
    }
    return ps;
}

}} // namespace
