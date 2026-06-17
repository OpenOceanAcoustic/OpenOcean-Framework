/// @file parameter_set.cpp — ParameterSet 实现（M01，透明哈希）。
#include "openocean/core/parameter/parameter_set.hpp"
#include <memory>
#include <sstream>

namespace openocean { namespace core {

void ParameterSet::set(const std::string& key, Value value) { if (!key.empty()) params_[key] = std::move(value); }

void ParameterSet::set_parameter_set(const std::string& key, std::shared_ptr<ParameterSet> ps) {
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
    auto dot = dot_path.find('.');
    if (dot == std::string::npos) return get(dot_path);
    auto* v = get(std::string_view(dot_path.data(), dot));
    if (!v || v->type() != ValueType::kString) return nullptr;
    // 嵌套不支持(避免循环依赖)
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
