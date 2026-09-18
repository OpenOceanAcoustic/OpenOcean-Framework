#include <charconv>
#include <cmath>

#include "openocean/contracts/field_binding.hpp"
#include "openocean/io/json.hpp"
namespace openocean::contracts {
namespace {
// Named old declaration adapter; new literals are already JSON values. Plain
// unquoted old strings remain strings, but malformed containers/numbers fail.
Result<nlohmann::json> legacy_literal(std::string_view value) {
    auto parsed = io::parse_json(value);
    if (parsed.ok()) return parsed;
    auto first = value.find_first_not_of(" \t\r\n");
    if (first != std::string_view::npos) {
        const auto ch = value[first];
        if (ch == '{' || ch == '[' || ch == '"' || ch == '-' || (ch >= '0' && ch <= '9'))
            return parsed;
    }
    return Result<nlohmann::json>::Ok(std::string(value));
}
Result<core::FieldPath> resolve(std::string_view text, const PayloadSchema* schema) {
    if (schema) {
        const auto* declared = schema->field(text);
        if (declared && declared->path) return Result<core::FieldPath>::Ok(*declared->path);
    }
    auto parsed = core::FieldPath::parse_legacy_dot(text);
    if (!parsed.ok()) return parsed;
    auto segments = parsed.value().segments();
    const FieldSchema* field = nullptr;
    for (std::size_t i = 0; i < segments.size(); ++i) {
        if (i == 0 && schema)
            field = schema->field(segments[i].key());
        else if (i == 1 && field &&
                 (field->type == PayloadValueType::kArrayFloat64 ||
                  field->type == PayloadValueType::kTensorFloat64)) {
            std::size_t index = 0;
            const auto& key = segments[i].key();
            const auto converted = std::from_chars(key.data(), key.data() + key.size(), index);
            if (converted.ec != std::errc{} || converted.ptr != key.data() + key.size())
                return Result<core::FieldPath>::Error(
                    ErrorCode::kSchemaViolation,
                    "Array field path requires an index; use explicit typed path segments");
            segments[i] = core::FieldPathSegment::index(index);
        }
    }
    return core::FieldPath::from_segments(std::move(segments));
}
Result<core::FieldPath> resolve_legacy_select(std::string_view text) {
    std::size_t index = 0;
    const auto converted = std::from_chars(text.data(), text.data() + text.size(), index);
    if (!text.empty() && converted.ec == std::errc{} &&
        converted.ptr == text.data() + text.size()) {
        return core::FieldPath::from_segments({core::FieldPathSegment::index(index)});
    }
    return resolve(text, nullptr);
}
}  // namespace
Status prepare_binding_paths(FieldBinding& binding, const PayloadSchema* source,
                             const PayloadSchema* target) {
    auto candidate = binding;
    if (candidate.source.type == BindingSourceType::kFixedValue && !candidate.source.literal) {
        auto value = legacy_literal(candidate.source.value);
        if (!value.ok()) return value.status();
        candidate.source.literal = std::move(value).value();
    }
    if (!candidate.target_path) {
        auto parsed = resolve(candidate.target_field, target);
        if (!parsed.ok()) return parsed.status();
        candidate.target_path = std::move(parsed).value();
    }
    if ((candidate.source.type == BindingSourceType::kUpstreamField ||
         candidate.source.type == BindingSourceType::kAdapterOutput) &&
        !candidate.source.path) {
        auto parsed = resolve(candidate.source.field_path, source);
        if (!parsed.ok()) return parsed.status();
        candidate.source.path = std::move(parsed).value();
    }
    for (auto& operation : candidate.mapping.operations) {
        if (!operation.argument_value && (operation.kind == MappingOperationKind::kDefaultValue ||
                                          operation.kind == MappingOperationKind::kScale ||
                                          operation.kind == MappingOperationKind::kOffset) &&
            !operation.argument.empty()) {
            auto value = operation.kind == MappingOperationKind::kDefaultValue
                             ? legacy_literal(operation.argument)
                             : io::parse_json(operation.argument);
            if (!value.ok() && (operation.kind == MappingOperationKind::kScale ||
                                operation.kind == MappingOperationKind::kOffset)) {
                return Status::Error(ErrorCode::kSchemaViolation,
                                     "Numeric mapping argument must be a finite number");
            }
            if (!value.ok()) return value.status();
            operation.argument_value = std::move(value).value();
        }
        if ((operation.kind == MappingOperationKind::kScale ||
             operation.kind == MappingOperationKind::kOffset) &&
            (!operation.argument_value || !operation.argument_value->is_number() ||
             !std::isfinite(operation.argument_value->get<double>())))
            return Status::Error(ErrorCode::kSchemaViolation,
                                 "Numeric mapping argument must be a finite number");
        if (operation.kind != MappingOperationKind::kSelect || operation.path) continue;
        auto parsed = resolve_legacy_select(operation.argument);
        if (!parsed.ok()) return parsed.status();
        operation.path = std::move(parsed).value();
    }
    candidate.target_field.clear();
    candidate.source.field_path.clear();
    if (candidate.source.literal) candidate.source.value.clear();
    for (auto& operation : candidate.mapping.operations)
        if (operation.path || operation.argument_value) operation.argument.clear();
    binding = std::move(candidate);
    return Status::Ok();
}
}  // namespace openocean::contracts
