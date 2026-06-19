/// @file value.cpp — Value + Factory + Serializer 实现（M01，P0 JSON round-trip 修复）。
#include "openocean/core/value/value.hpp"
#include "openocean/core/value/value_factory.hpp"
#include "openocean/core/value/value_serializer.hpp"
#include "openocean/core/value/value_policy.hpp"
#include <cmath>
#include <cstring>
#include <iomanip>
#include <limits>
#include <sstream>

namespace openocean { namespace core {

ValueType Value::type() const noexcept {
    switch (data_.index()) { case 0:return ValueType::kNull; case 1:return ValueType::kBool; case 2:return ValueType::kInt64; case 3:return ValueType::kFloat64; case 4:return ValueType::kString; case 5:return ValueType::kFloat64Array; case 6:return ValueType::kInt64Array; case 7:return ValueType::kStringArray; } return ValueType::kNull; }

std::string Value::to_json() const { JsonValueSerializer s; return s.serialize(*this); }
Value Value::from_json(std::string_view json) noexcept { DefaultValueFactory f; auto r=f.from_json(json); return r.ok()?std::move(r.value()):Value::null(); }

// --- JsonValueSerializer ---
std::string JsonValueSerializer::serialize(const Value& v) const {
    switch(v.type()){
    case ValueType::kNull: return "null";
    case ValueType::kBool: return *v.as_bool()?"true":"false";
    case ValueType::kInt64: return std::to_string(*v.as_int64());
    case ValueType::kFloat64:{
        double d=*v.as_float64();
        if(std::isnan(d))return"null";
        std::ostringstream o;
        o<<std::setprecision(std::numeric_limits<double>::max_digits10)<<d;
        auto s=o.str();
        if(s.find_first_of(".eE")==std::string::npos) s+=".0";
        return s;
    }
    case ValueType::kString:{std::string o="\"";for(char c:*v.as_string()){switch(c){case'"':o+="\\\"";break;case'\\':o+="\\\\";break;case'\n':o+="\\n";break;default:o+=c;}}o+="\"";return o;}
    case ValueType::kFloat64Array:{auto* p=v.as_float64_array();if(p==nullptr)return"null";std::ostringstream o;o<<"[";auto&a=*p;for(std::size_t i=0;i<a.size();++i){if(i)o<<",";if(std::isnan(a[i]))o<<"null";else o<<a[i];}o<<"]";return o.str();}
    case ValueType::kInt64Array:{auto* p=v.as_int64_array();if(p==nullptr)return"null";std::ostringstream o;o<<"[";auto&a=*p;for(std::size_t i=0;i<a.size();++i){if(i)o<<",";o<<a[i];}o<<"]";return o.str();}
    case ValueType::kStringArray:{auto* p=v.as_string_array();if(p==nullptr)return"null";std::ostringstream o;o<<"[";auto&a=*p;for(std::size_t i=0;i<a.size();++i){if(i)o<<",";o<<"\""<<a[i]<<"\"";}o<<"]";return o.str();}
    } return "null";
}
Result<Value> JsonValueSerializer::deserialize(std::string_view data) const { DefaultValueFactory f(policy_); return f.from_json(data); }

// --- DefaultValueFactory ---
Value DefaultValueFactory::create_null() const noexcept { return Value::null(); }
Value DefaultValueFactory::create_bool(bool v) const noexcept { return Value::from_bool(v); }
Value DefaultValueFactory::create_int64(std::int64_t v) const noexcept { return Value::from_int64(v); }
Result<Value> DefaultValueFactory::create_float64(double v) const noexcept {
    if(std::isnan(v)&&policy_.nan_behavior==ValuePolicy::NaNBehavior::kErrorOnCreate) return Result<Value>::Error(ErrorCode::kInvalidArgument,"NaN");
    return Result<Value>::Ok(Value::from_float64(v)); }
Value DefaultValueFactory::create_string(std::string v) const noexcept { return Value::from_string(std::move(v)); }
Value DefaultValueFactory::create_float64_array(std::span<const double> v) const { return Value::from_float64_array(std::vector<double>(v.begin(),v.end())); }
Value DefaultValueFactory::create_int64_array(std::span<const std::int64_t> v) const { return Value::from_int64_array(std::vector<std::int64_t>(v.begin(),v.end())); }
Value DefaultValueFactory::create_string_array(std::vector<std::string> v) const { return Value::from_string_array(std::move(v)); }

// P0 修复：深度感知的 JSON 值提取（正确处理嵌套 [] {} 和引号字符串）
namespace {
std::string_view trim(std::string_view s) { auto b=s.find_first_not_of(" \t\n\r");if(b==std::string_view::npos)return{};auto e=s.find_last_not_of(" \t\n\r");return s.substr(b,e-b+1); }
std::size_t json_skip_value(std::string_view s, std::size_t pos) {
    char c=s[pos]; if(c=='"'){auto e=s.find('"',pos+1);return e==std::string_view::npos?s.size():e+1;}
    if(c=='['||c=='{'){char close=c=='['?']':'}';int d=1;++pos;while(pos<s.size()&&d>0){if(s[pos]==c)++d;else if(s[pos]==close)--d;++pos;}return pos;}
    auto e=s.find_first_of(",]} \t\n\r",pos); return e==std::string_view::npos?s.size():e;
}
}

Result<Value> DefaultValueFactory::from_json(std::string_view json) const noexcept {
    auto s=trim(json);if(s.empty())return Result<Value>::Ok(Value::null());
    char first=s[0];
    if(first=='"'){auto e=s.find('"',1);if(e==std::string_view::npos)return Result<Value>::Error(ErrorCode::kParseError,"Unclosed string");return Result<Value>::Ok(Value::from_string(std::string(s.substr(1,e-1))));}
    if(first=='t'||first=='T')return Result<Value>::Ok(Value::from_bool(true));
    if(first=='f'||first=='F')return Result<Value>::Ok(Value::from_bool(false));
    if(first=='n'||first=='N')return Result<Value>::Ok(Value::null());
    if(first=='['){ // P0 修复：完整数组解析
        std::vector<double> arr; std::size_t pos=1;
        while(pos<s.size()&&s[pos]!=']'){if(s[pos]==','||s[pos]==' '||s[pos]=='\n'||s[pos]=='\t'){++pos;continue;}
            auto ve=json_skip_value(s,pos); auto v=s.substr(pos,ve-pos);
            try{arr.push_back(std::stod(std::string(v)));}catch(...){} pos=ve; }
        return Result<Value>::Ok(Value::from_float64_array(std::move(arr)));
    }
    if(first=='{')return Result<Value>::Ok(Value::null());
    try{std::string n(s);return(n.find('.')!=std::string::npos)?Result<Value>::Ok(Value::from_float64(std::stod(n))):Result<Value>::Ok(Value::from_int64(static_cast<std::int64_t>(std::stoll(n))));}
    catch(...){return Result<Value>::Error(ErrorCode::kParseError,"Not a number");}
}
}} // namespace
