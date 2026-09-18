#include "openocean/blueprint/language.hpp"

#include <set>
#include <stdexcept>

namespace openocean::blueprint {
namespace {
template <typename Enum>
Enum checked_enum(const std::string& text, Enum (*parse)(std::string_view) noexcept) {
    const auto result = parse(text);
    if (to_string(result) != text) throw std::invalid_argument("unknown language enum: " + text);
    return result;
}

Status invalid(std::string message, std::string field) {
    return Status::Error(ErrorCode::kSchemaViolation, std::move(message), "blueprint.language", {},
                         {}, std::move(field), "Repair the Blueprint language declaration.");
}
bool bad(std::string_view value) {
    return value.empty() || value.find('\0') != std::string_view::npos;
}
}  // namespace

std::string_view to_string(CallableKind v) noexcept {
    switch (v) {
        case CallableKind::kPureFunction:
            return "pure_function";
        case CallableKind::kProcedure:
            return "procedure";
        case CallableKind::kEventHandler:
            return "event_handler";
        case CallableKind::kNone:
            return "none";
    }
    return "none";
}
CallableKind callable_kind_from_string(std::string_view v) noexcept {
    if (v == "pure_function") return CallableKind::kPureFunction;
    if (v == "procedure") return CallableKind::kProcedure;
    if (v == "event_handler") return CallableKind::kEventHandler;
    return CallableKind::kNone;
}
std::string_view to_string(FunctionParameterDirection v) noexcept {
    return v == FunctionParameterDirection::kOutput ? "output" : "input";
}
FunctionParameterDirection function_parameter_direction_from_string(std::string_view v) noexcept {
    return v == "output" ? FunctionParameterDirection::kOutput : FunctionParameterDirection::kInput;
}
std::string_view to_string(InterfaceMethodKind v) noexcept {
    return v == InterfaceMethodKind::kEvent ? "event" : "function";
}
InterfaceMethodKind interface_method_kind_from_string(std::string_view v) noexcept {
    return v == "event" ? InterfaceMethodKind::kEvent : InterfaceMethodKind::kFunction;
}
std::string_view to_string(LanguageNodeKind v) noexcept {
    switch (v) {
        case LanguageNodeKind::kEntry:
            return "entry";
        case LanguageNodeKind::kReturn:
            return "return";
        case LanguageNodeKind::kCall:
            return "call";
        case LanguageNodeKind::kInterfaceCall:
            return "interface_call";
        case LanguageNodeKind::kEventEntry:
            return "event_entry";
        case LanguageNodeKind::kEventEmit:
            return "event_emit";
        case LanguageNodeKind::kStateRead:
            return "state_read";
        case LanguageNodeKind::kStateWrite:
            return "state_write";
        case LanguageNodeKind::kNone:
            return "none";
    }
    return "none";
}
LanguageNodeKind language_node_kind_from_string(std::string_view v) noexcept {
    if (v == "entry") return LanguageNodeKind::kEntry;
    if (v == "return") return LanguageNodeKind::kReturn;
    if (v == "call") return LanguageNodeKind::kCall;
    if (v == "interface_call") return LanguageNodeKind::kInterfaceCall;
    if (v == "event_entry") return LanguageNodeKind::kEventEntry;
    if (v == "event_emit") return LanguageNodeKind::kEventEmit;
    if (v == "state_read") return LanguageNodeKind::kStateRead;
    if (v == "state_write") return LanguageNodeKind::kStateWrite;
    return LanguageNodeKind::kNone;
}

bool FunctionSignature::empty() const noexcept {
    return kind == CallableKind::kNone && signature_id.empty() && parameters.empty();
}
Status FunctionSignature::validate() const {
    if (kind == CallableKind::kNone || bad(signature_id) || version == 0)
        return invalid("callable signature identity is invalid", "language.callable");
    std::set<std::string> ids;
    for (const auto& p : parameters) {
        if (bad(p.id) || bad(p.schema_id) || bad(p.type_id) || !ids.insert(p.id).second)
            return invalid("callable parameters must have unique typed identities",
                           "language.callable.parameters");
        if (p.direction == FunctionParameterDirection::kOutput && p.default_value)
            return invalid("output parameters cannot define defaults",
                           "language.callable.parameters.default_value");
    }
    return Status::Ok();
}
bool BlueprintLanguageContract::empty() const noexcept {
    return callable.empty() && state_cells.empty() && interface_methods.empty() &&
           interface_bindings.empty();
}
Status BlueprintLanguageContract::validate(std::string_view type) const {
    if (type == "function_blueprint") {
        auto s = callable.validate();
        if (!s.ok()) return s;
    } else if (!callable.empty())
        return invalid("only function assets may declare callables", "language.callable");
    if (type == "blueprint_interface" && interface_methods.empty())
        return invalid("interface asset requires methods", "language.interface_methods");
    std::set<std::string> states, methods;
    std::set<std::pair<std::string, std::string>> bindings;
    for (const auto& s : state_cells)
        if (bad(s.id) || bad(s.schema_id) || bad(s.type_id) || s.max_bytes == 0 ||
            !states.insert(s.id).second)
            return invalid("invalid state cell", "language.state_cells");
    for (const auto& m : interface_methods) {
        if (bad(m.method_id) || !methods.insert(m.method_id).second)
            return invalid("invalid interface method", "language.interface_methods");
        auto s = m.signature.validate();
        if (!s.ok()) return s;
    }
    for (const auto& b : interface_bindings) {
        const auto key = std::make_pair(b.interface_asset_id, b.method_id);
        if (bad(b.interface_asset_id) || bad(b.method_id) || bad(b.implementation_asset_id) ||
            !bindings.insert(key).second)
            return invalid("invalid interface binding", "language.interface_bindings");
    }
    return Status::Ok();
}
bool LanguageNodeSpec::empty() const noexcept {
    return kind == LanguageNodeKind::kNone && target_asset_id.empty() &&
           interface_asset_id.empty() && method_id.empty() && state_id.empty();
}

void to_json(nlohmann::json& j, const FunctionParameter& v) {
    j = {{"id", v.id},
         {"direction", std::string(to_string(v.direction))},
         {"schema_id", v.schema_id},
         {"type_id", v.type_id},
         {"required", v.required}};
    if (v.default_value) j["default_value"] = *v.default_value;
}
void from_json(const nlohmann::json& j, FunctionParameter& v) {
    v.id = j.value("id", "");
    v.direction =
        checked_enum(j.value("direction", "input"), function_parameter_direction_from_string);
    v.schema_id = j.value("schema_id", "");
    v.type_id = j.value("type_id", "");
    v.required = j.value("required", false);
    if (j.contains("default_value")) v.default_value = j["default_value"];
}
void to_json(nlohmann::json& j, const FunctionSignature& v) {
    j = {{"kind", std::string(to_string(v.kind))},
         {"signature_id", v.signature_id},
         {"version", v.version},
         {"parameters", v.parameters}};
}
void from_json(const nlohmann::json& j, FunctionSignature& v) {
    v.kind = checked_enum(j.value("kind", "none"), callable_kind_from_string);
    v.signature_id = j.value("signature_id", "");
    v.version = j.value("version", 1U);
    v.parameters = j.value("parameters", std::vector<FunctionParameter>{});
}
void to_json(nlohmann::json& j, const StateCellSpec& v) {
    j = {{"id", v.id},
         {"schema_id", v.schema_id},
         {"type_id", v.type_id},
         {"default_value", v.default_value},
         {"max_bytes", v.max_bytes}};
}
void from_json(const nlohmann::json& j, StateCellSpec& v) {
    v.id = j.value("id", "");
    v.schema_id = j.value("schema_id", "");
    v.type_id = j.value("type_id", "");
    v.default_value = j.value("default_value", nlohmann::json{});
    v.max_bytes = j.value("max_bytes", std::size_t{1024U} * 1024U);
}
void to_json(nlohmann::json& j, const InterfaceMethodSpec& v) {
    j = {{"method_id", v.method_id},
         {"kind", std::string(to_string(v.kind))},
         {"signature", v.signature}};
}
void from_json(const nlohmann::json& j, InterfaceMethodSpec& v) {
    v.method_id = j.value("method_id", "");
    v.kind = checked_enum(j.value("kind", "function"), interface_method_kind_from_string);
    v.signature = j.value("signature", FunctionSignature{});
}
void to_json(nlohmann::json& j, const InterfaceBindingSpec& v) {
    j = {{"interface_asset_id", v.interface_asset_id},
         {"method_id", v.method_id},
         {"implementation_asset_id", v.implementation_asset_id}};
}
void from_json(const nlohmann::json& j, InterfaceBindingSpec& v) {
    v.interface_asset_id = j.value("interface_asset_id", "");
    v.method_id = j.value("method_id", "");
    v.implementation_asset_id = j.value("implementation_asset_id", "");
}
void to_json(nlohmann::json& j, const BlueprintLanguageContract& v) {
    j = {{"callable", v.callable},
         {"state_cells", v.state_cells},
         {"interface_methods", v.interface_methods},
         {"interface_bindings", v.interface_bindings}};
}
void from_json(const nlohmann::json& j, BlueprintLanguageContract& v) {
    v.callable = j.value("callable", FunctionSignature{});
    v.state_cells = j.value("state_cells", std::vector<StateCellSpec>{});
    v.interface_methods = j.value("interface_methods", std::vector<InterfaceMethodSpec>{});
    v.interface_bindings = j.value("interface_bindings", std::vector<InterfaceBindingSpec>{});
}
void to_json(nlohmann::json& j, const LanguageNodeSpec& v) {
    j = {{"kind", std::string(to_string(v.kind))}};
    if (!v.target_asset_id.empty()) j["target_asset_id"] = v.target_asset_id;
    if (!v.interface_asset_id.empty()) j["interface_asset_id"] = v.interface_asset_id;
    if (!v.method_id.empty()) j["method_id"] = v.method_id;
    if (!v.state_id.empty()) j["state_id"] = v.state_id;
}
void from_json(const nlohmann::json& j, LanguageNodeSpec& v) {
    v.kind = checked_enum(j.value("kind", "none"), language_node_kind_from_string);
    v.target_asset_id = j.value("target_asset_id", "");
    v.interface_asset_id = j.value("interface_asset_id", "");
    v.method_id = j.value("method_id", "");
    v.state_id = j.value("state_id", "");
}
}  // namespace openocean::blueprint
