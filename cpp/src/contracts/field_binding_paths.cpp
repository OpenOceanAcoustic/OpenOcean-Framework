#include "openocean/contracts/field_binding.hpp"
#include <charconv>
namespace openocean::contracts {
namespace {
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
        if (i == 0 && schema) field = schema->field(segments[i].key());
        else if (i == 1 && field &&
                 (field->type == PayloadValueType::kArrayFloat64 || field->type == PayloadValueType::kTensorFloat64)) {
            std::size_t index = 0;
            const auto& key = segments[i].key();
            const auto converted = std::from_chars(key.data(), key.data() + key.size(), index);
            if (converted.ec != std::errc{} || converted.ptr != key.data() + key.size())
                return Result<core::FieldPath>::Error(ErrorCode::kSchemaViolation,
                    "Array field path requires an index; use explicit typed path segments");
            segments[i] = core::FieldPathSegment::index(index);
        }
    }
    return core::FieldPath::from_segments(std::move(segments));
}
}
Status prepare_binding_paths(FieldBinding& binding, const PayloadSchema* source, const PayloadSchema* target) {
    auto candidate = binding;
    if (!candidate.target_path) {
        auto parsed = resolve(candidate.target_field, target);
        if (!parsed.ok()) return parsed.status();
        candidate.target_path = std::move(parsed).value();
    }
    if ((candidate.source.type == BindingSourceType::kUpstreamField ||
         candidate.source.type == BindingSourceType::kAdapterOutput) && !candidate.source.path) {
        auto parsed = resolve(candidate.source.field_path, source);
        if (!parsed.ok()) return parsed.status();
        candidate.source.path = std::move(parsed).value();
    }
    for (auto& operation : candidate.mapping.operations) {
        if (operation.kind != MappingOperationKind::kSelect || operation.path) continue;
        auto parsed = resolve(operation.argument, nullptr);
        if (!parsed.ok()) return parsed.status();
        operation.path = std::move(parsed).value();
    }
    candidate.target_field.clear();
    candidate.source.field_path.clear();
    for (auto& operation : candidate.mapping.operations) if (operation.path) operation.argument.clear();
    binding = std::move(candidate);
    return Status::Ok();
}
}
