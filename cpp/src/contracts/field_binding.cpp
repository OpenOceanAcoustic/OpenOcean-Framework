#include "openocean/contracts/field_binding.hpp"

#include <cerrno>
#include <cmath>
#include <cstdlib>
#include <nlohmann/json.hpp>
#include <stdexcept>

#include "openocean/io/json.hpp"

namespace openocean::contracts {

std::string_view to_string(BindingSourceType type) noexcept {
    switch (type) {
        case BindingSourceType::kUpstreamField:
            return "upstream_field";
        case BindingSourceType::kFixedValue:
            return "fixed_value";
        case BindingSourceType::kGraphParam:
            return "graph_param";
        case BindingSourceType::kRuntimeParam:
            return "runtime_param";
        case BindingSourceType::kAdapterOutput:
            return "adapter_output";
        case BindingSourceType::kUnknown:
            return "unknown";
    }
    return "unknown";
}

BindingSourceType binding_source_type_from_string(std::string_view text) noexcept {
    if (text == "upstream_field") return BindingSourceType::kUpstreamField;
    if (text == "fixed_value") return BindingSourceType::kFixedValue;
    if (text == "graph_param") return BindingSourceType::kGraphParam;
    if (text == "runtime_param") return BindingSourceType::kRuntimeParam;
    if (text == "adapter_output") return BindingSourceType::kAdapterOutput;
    return BindingSourceType::kUnknown;
}

BindingSource BindingSource::upstream_field(std::string node_id, std::string field_path) {
    BindingSource source;
    source.type = BindingSourceType::kUpstreamField;
    source.node_id = std::move(node_id);
    source.field_path = std::move(field_path);
    return source;
}

BindingSource BindingSource::fixed_value(std::string value) {
    BindingSource source;
    source.type = BindingSourceType::kFixedValue;
    source.value = std::move(value);
    return source;
}

BindingSource BindingSource::fixed_value_object(nlohmann::json value) {
    BindingSource source;
    source.type = BindingSourceType::kFixedValue;
    source.literal = std::move(value);
    return source;
}

BindingSource BindingSource::graph_param(std::string name) {
    BindingSource source;
    source.type = BindingSourceType::kGraphParam;
    source.parameter_name = std::move(name);
    return source;
}

BindingSource BindingSource::runtime_param(std::string name) {
    BindingSource source;
    source.type = BindingSourceType::kRuntimeParam;
    source.parameter_name = std::move(name);
    return source;
}

BindingSource BindingSource::adapter_output(std::string field_path) {
    BindingSource source;
    source.type = BindingSourceType::kAdapterOutput;
    source.field_path = std::move(field_path);
    return source;
}

bool BindingSource::operator==(const BindingSource& rhs) const noexcept {
    return type == rhs.type && node_id == rhs.node_id && field_path == rhs.field_path &&
           path == rhs.path && value == rhs.value && parameter_name == rhs.parameter_name &&
           literal == rhs.literal;
}

std::string_view to_string(MappingOperationKind kind) noexcept {
    switch (kind) {
        case MappingOperationKind::kRename:
            return "rename";
        case MappingOperationKind::kSelect:
            return "select";
        case MappingOperationKind::kSlice:
            return "slice";
        case MappingOperationKind::kReshape:
            return "reshape";
        case MappingOperationKind::kUnitConvert:
            return "unit_convert";
        case MappingOperationKind::kScale:
            return "scale";
        case MappingOperationKind::kOffset:
            return "offset";
        case MappingOperationKind::kDefaultValue:
            return "default_value";
        case MappingOperationKind::kMerge:
            return "merge";
        case MappingOperationKind::kSplit:
            return "split";
        case MappingOperationKind::kUnknown:
            return "unknown";
    }
    return "unknown";
}

MappingOperationKind mapping_operation_kind_from_string(std::string_view text) noexcept {
    if (text == "rename") return MappingOperationKind::kRename;
    if (text == "select") return MappingOperationKind::kSelect;
    if (text == "slice") return MappingOperationKind::kSlice;
    if (text == "reshape") return MappingOperationKind::kReshape;
    if (text == "unit_convert") return MappingOperationKind::kUnitConvert;
    if (text == "scale") return MappingOperationKind::kScale;
    if (text == "offset") return MappingOperationKind::kOffset;
    if (text == "default_value") return MappingOperationKind::kDefaultValue;
    if (text == "merge") return MappingOperationKind::kMerge;
    if (text == "split") return MappingOperationKind::kSplit;
    return MappingOperationKind::kUnknown;
}

bool is_supported_declarative_mapping_operation(MappingOperationKind kind) noexcept {
    switch (kind) {
        case MappingOperationKind::kRename:
        case MappingOperationKind::kSelect:
        case MappingOperationKind::kScale:
        case MappingOperationKind::kOffset:
        case MappingOperationKind::kDefaultValue:
            return true;
        case MappingOperationKind::kSlice:
        case MappingOperationKind::kReshape:
        case MappingOperationKind::kUnitConvert:
        case MappingOperationKind::kMerge:
        case MappingOperationKind::kSplit:
        case MappingOperationKind::kUnknown:
            return false;
    }
    return false;
}

bool is_deferred_mapping_operation(MappingOperationKind kind) noexcept {
    switch (kind) {
        case MappingOperationKind::kSlice:
        case MappingOperationKind::kReshape:
        case MappingOperationKind::kUnitConvert:
        case MappingOperationKind::kMerge:
        case MappingOperationKind::kSplit:
            return true;
        case MappingOperationKind::kRename:
        case MappingOperationKind::kSelect:
        case MappingOperationKind::kScale:
        case MappingOperationKind::kOffset:
        case MappingOperationKind::kDefaultValue:
        case MappingOperationKind::kUnknown:
            return false;
    }
    return false;
}

bool mapping_operation_requires_argument(MappingOperationKind kind) noexcept {
    switch (kind) {
        case MappingOperationKind::kSelect:
        case MappingOperationKind::kScale:
        case MappingOperationKind::kOffset:
        case MappingOperationKind::kDefaultValue:
            return true;
        case MappingOperationKind::kRename:
        case MappingOperationKind::kSlice:
        case MappingOperationKind::kReshape:
        case MappingOperationKind::kUnitConvert:
        case MappingOperationKind::kMerge:
        case MappingOperationKind::kSplit:
        case MappingOperationKind::kUnknown:
            return false;
    }
    return false;
}

bool MappingOperation::operator==(const MappingOperation& rhs) const noexcept {
    return kind == rhs.kind && argument == rhs.argument && path == rhs.path &&
           argument_value == rhs.argument_value;
}

namespace {

bool mapping_operation_requires_finite_number(MappingOperationKind kind) noexcept {
    return kind == MappingOperationKind::kScale || kind == MappingOperationKind::kOffset;
}

bool is_ascii_space(char ch) noexcept {
    return ch == ' ' || ch == '\t' || ch == '\n' || ch == '\r' || ch == '\f' || ch == '\v';
}

bool is_finite_double_text(const std::string& text) noexcept {
    if (text.empty()) return false;
    errno = 0;
    const char* begin = text.c_str();
    char* end = nullptr;
    const double value = std::strtod(begin, &end);
    if (begin == end || errno == ERANGE || !std::isfinite(value)) return false;
    while (end != nullptr && *end != '\0') {
        if (!is_ascii_space(*end)) return false;
        ++end;
    }
    return true;
}

}  // namespace

ContractValidationResult MappingExpression::validate() const {
    ContractValidationResult result;
    for (std::size_t i = 0; i < operations.size(); ++i) {
        const auto& op = operations[i];
        const auto field_prefix = "mapping.operations[" + std::to_string(i) + "]";
        if (op.kind == MappingOperationKind::kUnknown) {
            result.add_error("OO-CONTRACT-MAPPING-001", "mapping operation kind is unknown",
                             field_prefix + ".kind",
                             "Use a supported declarative mapping operation.");
            continue;
        }
        if (is_deferred_mapping_operation(op.kind)) {
            result.add_error(
                "OO-CONTRACT-MAPPING-002",
                "mapping operation is deferred and cannot be used as a direct declarative mapping",
                field_prefix + ".kind",
                "Use an adapter or wait for a dedicated audited operation implementation.");
        }
        if (op.argument.find('\0') != std::string::npos) {
            result.add_error("OO-CONTRACT-MAPPING-005", "mapping operation argument contains NUL",
                             field_prefix + ".argument", "Use text-safe mapping arguments only.");
        }
        if (mapping_operation_requires_argument(op.kind) && op.argument.empty() && !op.path &&
            !op.argument_value) {
            result.add_error("OO-CONTRACT-MAPPING-003", "mapping operation requires an argument",
                             field_prefix + ".argument",
                             "Provide the required declarative mapping argument.");
        }
        if (mapping_operation_requires_finite_number(op.kind) &&
            !(op.argument_value ? op.argument_value->is_number() &&
                                      std::isfinite(op.argument_value->get<double>())
                                : is_finite_double_text(op.argument))) {
            result.add_error("OO-CONTRACT-MAPPING-004",
                             "numeric mapping operation argument must be a finite number",
                             field_prefix + ".argument",
                             "Use a finite floating point value such as 1.0 or -3.5.");
        }
    }
    return result;
}

bool MappingExpression::operator==(const MappingExpression& rhs) const noexcept {
    return operations == rhs.operations;
}

namespace {

std::string snapshot_bool(bool value) { return value ? "true" : "false"; }

}  // namespace

ContractValidationResult FieldBinding::validate(const PayloadSchema& target_schema) const {
    ContractValidationResult result;
    if (target_field.empty() && !target_path) {
        result.add_error("OO-CONTRACT-BINDING-001", "field binding requires target field",
                         "target_field", "Bind a specific downstream payload field.");
    } else if ((target_path && !target_path->empty() &&
                target_schema.field(*target_path) == nullptr) ||
               (!target_path && target_schema.field(target_field) == nullptr)) {
        result.add_error("OO-CONTRACT-BINDING-002",
                         "field binding target does not exist in target schema", "target_field",
                         "Choose a field declared by the downstream payload schema.");
    }
    if (source.type == BindingSourceType::kUnknown) {
        result.add_error(
            "OO-CONTRACT-BINDING-003", "field binding source type is unknown", "source.type",
            "Use upstream field, fixed value, graph param, runtime param, or adapter output.");
    }
    if (source.type == BindingSourceType::kUpstreamField &&
        (source.node_id.empty() || (source.field_path.empty() && !source.path))) {
        result.add_error("OO-CONTRACT-BINDING-004",
                         "upstream field binding requires node_id and field_path", "source",
                         "Reference the upstream node and field.");
    }
    if ((source.type == BindingSourceType::kGraphParam ||
         source.type == BindingSourceType::kRuntimeParam) &&
        source.parameter_name.empty()) {
        result.add_error("OO-CONTRACT-BINDING-005", "parameter binding requires parameter name",
                         "source.parameter_name", "Declare the graph or runtime parameter name.");
    }
    if (source.type == BindingSourceType::kAdapterOutput && source.field_path.empty() &&
        !source.path) {
        result.add_error("OO-CONTRACT-BINDING-006", "adapter output binding requires field_path",
                         "source.field_path",
                         "Reference a field from the selected adapter output.");
    }
    result.merge(mapping.validate());
    return result;
}

std::map<std::string, std::string> FieldBinding::to_snapshot_attributes(
    std::string_view prefix) const {
    const std::string p(prefix);
    std::map<std::string, std::string> attrs;
    const auto target_text = target_path ? target_path->legacy_dot() : Result<std::string>::Ok(target_field);
    const auto source_text = source.path ? source.path->legacy_dot()
                                         : Result<std::string>::Ok(source.field_path);
    attrs[p + ".target_field"] = target_text.ok() ? target_text.value() : target_path->to_json().dump();
    attrs[p + ".source_type"] = std::string(to_string(source.type));
    attrs[p + ".source_node_id"] = source.node_id;
    attrs[p + ".source_field_path"] =
        source_text.ok() ? source_text.value() : source.path->to_json().dump();
    attrs[p + ".fixed_value"] = source.literal ? source.literal->dump() : source.value;
    attrs[p + ".parameter_name"] = source.parameter_name;
    attrs[p + ".mapping_operation_count"] = std::to_string(mapping.operations.size());
    attrs[p + ".has_mapping"] = snapshot_bool(!mapping.operations.empty());

    for (std::size_t i = 0; i < mapping.operations.size(); ++i) {
        const auto& op = mapping.operations[i];
        const auto op_prefix = p + ".mapping." + std::to_string(i);
        attrs[op_prefix + ".kind"] = std::string(to_string(op.kind));
        if (op.path) {
            const auto text = op.path->legacy_dot();
            attrs[op_prefix + ".argument"] = text.ok() ? text.value() : op.path->to_json().dump();
        } else if (op.argument_value) {
            attrs[op_prefix + ".argument"] = op.argument_value->dump();
        } else {
            attrs[op_prefix + ".argument"] = op.argument;
        }
    }
    return attrs;
}

nlohmann::json FieldBinding::to_json_value() const {
    nlohmann::json j;
    if (target_path)
        j["target_path"] = target_path->to_json();
    else
        j["target_field"] = target_field;
    j["source"] = {
        {"type", std::string(to_string(source.type))},
        {"node_id", source.node_id},
        {"field_path", source.field_path},
        {"value", source.value},
        {"parameter_name", source.parameter_name},
    };
    if (source.path) {
        j["source"].erase("field_path");
        j["source"]["path"] = source.path->to_json();
    }
    if (source.literal) {
        j["source"].erase("value");
        j["source"]["literal"] = *source.literal;
    }
    j["mapping"] = nlohmann::json::array();
    for (const auto& op : mapping.operations) {
        j["mapping"].push_back({
            {"kind", std::string(to_string(op.kind))},
            {"argument", op.argument},
        });
        if (op.path) {
            j["mapping"].back().erase("argument");
            j["mapping"].back()["path"] = op.path->to_json();
        }
        if (op.argument_value) {
            j["mapping"].back().erase("argument");
            j["mapping"].back()["argument_value"] = *op.argument_value;
        }
    }
    return j;
}
std::string FieldBinding::to_json() const { return to_json_value().dump(); }
Result<FieldBinding> FieldBinding::from_json(std::string_view json_text) noexcept {
    auto parsed = io::parse_json(json_text);
    if (!parsed.ok()) return Result<FieldBinding>::Error(parsed.status());
    return from_json_value(parsed.value());
}
Result<FieldBinding> FieldBinding::from_json_value(const nlohmann::json& j) noexcept try {
    auto valid = io::validate_json(j);
    if (!valid.ok()) return Result<FieldBinding>::Error(valid);
    if (!j.is_object()) {
        return Result<FieldBinding>::Error(ErrorCode::kParseError, "field binding json is invalid");
    }
    if (j.contains("source") && !j.at("source").is_object())
        throw std::invalid_argument("source must be an object");
    if (j.contains("mapping") && !j.at("mapping").is_array())
        throw std::invalid_argument("mapping must be an array");
    FieldBinding binding;
    if (j.contains("target_path") && j.contains("target_field"))
        throw std::invalid_argument("target_path and legacy target_field cannot coexist");
    binding.target_field = j.value("target_field", "");
    if (j.contains("target_path")) {
        auto parsed = core::FieldPath::from_json(j.at("target_path"));
        if (!parsed.ok()) return Result<FieldBinding>::Error(parsed.status());
        binding.target_path = std::move(parsed).value();
    }
    if (auto it = j.find("source"); it != j.end() && it->is_object()) {
        binding.source.type = binding_source_type_from_string(it->value("type", ""));
        binding.source.node_id = it->value("node_id", "");
        if (it->contains("path") && it->contains("field_path"))
            throw std::invalid_argument("source path and legacy field_path cannot coexist");
        binding.source.field_path = it->value("field_path", "");
        if (it->contains("path")) {
            auto parsed = core::FieldPath::from_json(it->at("path"));
            if (!parsed.ok()) return Result<FieldBinding>::Error(parsed.status());
            binding.source.path = std::move(parsed).value();
        }
        if (it->contains("literal") && it->contains("value"))
            throw std::invalid_argument("literal and legacy value cannot coexist");
        binding.source.value = it->value("value", "");
        if (it->contains("literal")) binding.source.literal = it->at("literal");
        binding.source.parameter_name = it->value("parameter_name", "");
    }
    if (auto it = j.find("mapping"); it != j.end() && it->is_array()) {
        for (const auto& item : *it) {
            if (!item.is_object()) throw std::invalid_argument("array entry must be an object");
            binding.mapping.operations.push_back(MappingOperation{
                .kind = mapping_operation_kind_from_string(item.value("kind", "")),
                .argument = item.value("argument", ""),
            });
            if (item.contains("argument_value")) {
                if (item.contains("argument") || item.contains("path"))
                    throw std::invalid_argument(
                        "operation argument representations cannot coexist");
                binding.mapping.operations.back().argument_value = item.at("argument_value");
            }
            if (item.contains("path")) {
                if (item.contains("argument"))
                    throw std::invalid_argument("mapping path and argument cannot coexist");
                auto parsed = core::FieldPath::from_json(item.at("path"));
                if (!parsed.ok()) return Result<FieldBinding>::Error(parsed.status());
                binding.mapping.operations.back().path = std::move(parsed).value();
            }
        }
    }
    return Result<FieldBinding>::Ok(std::move(binding));
} catch (const std::exception& error) {
    return Result<FieldBinding>::Error(ErrorCode::kParseError, error.what());
} catch (...) {
    return Result<FieldBinding>::Error(ErrorCode::kParseError, "invalid FieldBinding JSON");
}

bool FieldBinding::operator==(const FieldBinding& rhs) const noexcept {
    return target_field == rhs.target_field && source == rhs.source && mapping == rhs.mapping &&
           target_path == rhs.target_path;
}

}  // namespace openocean::contracts
