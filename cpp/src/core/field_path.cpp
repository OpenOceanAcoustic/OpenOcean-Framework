#include "openocean/core/field_path.hpp"

#include <limits>
#include <utility>

namespace openocean::core {
namespace {
Status error(ErrorCode code, std::string message) {
    return Status::Error(code, std::move(message), "core.field_path");
}
}  // namespace
Result<FieldPath> FieldPath::from_segments(std::vector<FieldPathSegment> segments) {
    if (segments.size() > kMaxDepth)
        return Result<FieldPath>::Error(
            error(ErrorCode::kResourceExhausted, "field path exceeds depth budget"));
    for (const auto& segment : segments)
        if (segment.is_key() &&
            (segment.key().size() > kMaxKeyBytes || segment.key().find('\0') != std::string::npos))
            return Result<FieldPath>::Error(
                error(ErrorCode::kInvalidArgument, "invalid field path key"));
    FieldPath result;
    result.segments_ = std::move(segments);
    return Result<FieldPath>::Ok(std::move(result));
}
Result<FieldPath> FieldPath::from_json(const nlohmann::json& value) {
    if (!value.is_array() || value.size() > kMaxDepth)
        return Result<FieldPath>::Error(
            error(ErrorCode::kSchemaViolation, "field path requires a bounded segment array"));
    std::vector<FieldPathSegment> segments;
    for (const auto& item : value) {
        if (item.is_string())
            segments.push_back(FieldPathSegment::key(item.get<std::string>()));
        else if (item.is_number_unsigned() ||
                 (item.is_number_integer() && item.get<std::int64_t>() >= 0)) {
            const auto index = item.get<std::uint64_t>();
            if (index > std::numeric_limits<std::size_t>::max())
                return Result<FieldPath>::Error(
                    error(ErrorCode::kInvalidArgument, "array index exceeds platform range"));
            segments.push_back(FieldPathSegment::index(static_cast<std::size_t>(index)));
        } else
            return Result<FieldPath>::Error(
                error(ErrorCode::kTypeMismatch,
                      "field path segment must be an object key or nonnegative index"));
    }
    return from_segments(std::move(segments));
}
Result<FieldPath> FieldPath::parse_legacy_dot(std::string_view text) {
    if (text.empty()) return Result<FieldPath>::Ok(root());
    std::vector<FieldPathSegment> segments;
    std::size_t start = 0;
    while (start <= text.size()) {
        const auto end = text.find('.', start);
        const auto token = text.substr(start, end == text.npos ? text.npos : end - start);
        if (token.empty() || segments.size() >= kMaxDepth)
            return Result<FieldPath>::Error(
                error(ErrorCode::kInvalidArgument,
                      "legacy field path contains an empty segment or exceeds depth"));
        segments.push_back(FieldPathSegment::key(std::string(token)));
        if (end == text.npos) break;
        start = end + 1;
    }
    return from_segments(std::move(segments));
}
nlohmann::json FieldPath::to_json() const {
    auto result = nlohmann::json::array();
    for (const auto& segment : segments_) {
        if (segment.is_key())
            result.push_back(segment.key());
        else
            result.push_back(segment.index());
    }
    return result;
}
Result<std::string> FieldPath::legacy_dot() const {
    std::string result;
    bool first = true;
    for (const auto& segment : segments_) {
        if (segment.is_key() &&
            (segment.key().empty() || segment.key().find('.') != std::string::npos))
            return Result<std::string>::Error(
                error(ErrorCode::kInvalidArgument,
                      "field key cannot be represented by legacy dot syntax"));
        if (!first) result += '.';
        first = false;
        result += segment.is_key() ? segment.key() : std::to_string(segment.index());
    }
    return Result<std::string>::Ok(std::move(result));
}
Result<nlohmann::json> FieldPath::read(const nlohmann::json& root_value) const {
    const auto* cursor = &root_value;
    for (const auto& segment : segments_) {
        if (segment.is_key()) {
            if (!cursor->is_object())
                return Result<nlohmann::json>::Error(
                    error(ErrorCode::kTypeMismatch, "field path expected object"));
            const auto found = cursor->find(segment.key());
            if (found == cursor->end())
                return Result<nlohmann::json>::Error(
                    error(ErrorCode::kFieldMissing, "field path key is absent"));
            cursor = &*found;
        } else {
            if (!cursor->is_array())
                return Result<nlohmann::json>::Error(
                    error(ErrorCode::kTypeMismatch, "field path expected array"));
            if (segment.index() >= cursor->size())
                return Result<nlohmann::json>::Error(
                    error(ErrorCode::kFieldMissing, "field path index is absent"));
            cursor = &(*cursor)[segment.index()];
        }
    }
    return Result<nlohmann::json>::Ok(*cursor);
}
Status FieldPath::assign(nlohmann::json& root_value, nlohmann::json value,
                         bool create_missing) const {
    if (empty()) {
        root_value = std::move(value);
        return Status::Ok();
    }
    auto staged = root_value;
    auto* cursor = &staged;
    for (std::size_t i = 0; i < segments_.size(); ++i) {
        const auto& segment = segments_[i];
        const bool last = i + 1 == segments_.size();
        if (cursor->is_null() && create_missing)
            *cursor = segment.is_key() ? nlohmann::json::object() : nlohmann::json::array();
        if (segment.is_key()) {
            if (!cursor->is_object())
                return error(ErrorCode::kTypeMismatch, "field write expected object");
            const auto found = cursor->find(segment.key());
            if (found == cursor->end() && !create_missing)
                return error(ErrorCode::kFieldMissing, "field write key is absent");
            cursor = &(*cursor)[segment.key()];
        } else {
            if (!cursor->is_array())
                return error(ErrorCode::kTypeMismatch, "field write expected array");
            // Append one explicit element only; never create unbounded sparse arrays.
            if (segment.index() == cursor->size() && create_missing) cursor->push_back(nullptr);
            if (segment.index() >= cursor->size())
                return error(ErrorCode::kFieldMissing, "field write index is absent");
            cursor = &(*cursor)[segment.index()];
        }
        if (last) *cursor = std::move(value);
    }
    root_value = std::move(staged);
    return Status::Ok();
}
}  // namespace openocean::core
