#include "openocean/wire/stable_abi.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <map>
#include <nlohmann/json.hpp>
#include <sstream>
#include <string>
#include <utility>

#include "openocean/contracts/domain_contract.hpp"
#include "openocean/hashing/hash_builder.hpp"
#include "openocean/io/json.hpp"

namespace openocean::wire {

namespace {

using Json = nlohmann::ordered_json;

[[nodiscard]] Status wire_error(ErrorCode code, std::string message, std::string field_path,
                                std::string suggestion) {
    return Status::Error(code, std::move(message), stable_abi_status_location(), {}, {},
                         std::move(field_path), std::move(suggestion));
}

[[nodiscard]] bool contains_nul(std::string_view value) noexcept {
    return value.find('\0') != std::string_view::npos;
}

[[nodiscard]] std::string hash_with_prefix(std::string_view prefix, std::string_view text) {
    hashing::HashBuilder builder;
    builder.update(prefix);
    builder.update(text);
    return "xxh256:" + builder.finalize().to_hex();
}

[[nodiscard]] std::string hash_bytes_with_prefix(std::string_view prefix,
                                                 const std::vector<std::uint8_t>& bytes) {
    hashing::HashBuilder builder;
    builder.update(prefix);
    if (!bytes.empty()) builder.update(bytes.data(), bytes.size());
    return "xxh256:" + builder.finalize().to_hex();
}

[[nodiscard]] Json field_to_canonical_json(const contracts::FieldSchema& field) {
    Json j;
    j["id"] = field.id;
    j["type"] = std::string(contracts::to_string(field.type));
    j["required"] = field.required;
    if (!field.unit.empty()) j["unit"] = field.unit;
    if (field.min.has_value()) j["min"] = *field.min;
    if (field.max.has_value()) j["max"] = *field.max;
    if (!field.enum_values.empty()) j["enum_values"] = field.enum_values;
    if (!field.shape.empty()) j["shape"] = field.shape;
    if (!field.semantic_tags.empty()) j["semantic_tags"] = field.semantic_tags;
    return j;
}

[[nodiscard]] Result<Json> parse_wire_json(std::string_view text,
                                           std::size_t max_bytes = 16U * 1024U * 1024U) {
    auto parsed = io::parse_json(text, {.max_bytes = max_bytes});
    if (!parsed.ok()) return Result<Json>::Error(parsed.status());
    return Result<Json>::Ok(Json(parsed.value()));
}

[[nodiscard]] Status write_string_checked(BinaryWriter& writer, std::string_view value,
                                          std::size_t max_bytes, std::string field_path) {
    if (contains_nul(value)) {
        return wire_error(ErrorCode::kInvalidArgument, "stable ABI string field contains NUL",
                          std::move(field_path), "Remove embedded NUL bytes before encoding.");
    }
    if (value.size() > max_bytes) {
        return wire_error(ErrorCode::kResourceExhausted,
                          "stable ABI string field exceeds byte limit", std::move(field_path),
                          "Use a smaller value or pass large data as an artifact.");
    }
    return writer.string_value(value);
}

[[nodiscard]] Status write_f64_array(BinaryWriter& writer, const Json& value,
                                     std::size_t max_elements, std::string field_path) {
    if (!value.is_array()) {
        return wire_error(ErrorCode::kTypeMismatch, "stable ABI field must be an array",
                          std::move(field_path), "Pass an array of finite float64 values.");
    }
    if (value.size() > max_elements || value.size() > std::numeric_limits<std::uint32_t>::max()) {
        return wire_error(ErrorCode::kResourceExhausted,
                          "stable ABI array field exceeds element limit", std::move(field_path),
                          "Use SharedArtifact for large arrays.");
    }
    writer.u32(static_cast<std::uint32_t>(value.size()));
    for (std::size_t i = 0; i < value.size(); ++i) {
        if (!value[i].is_number()) {
            return wire_error(ErrorCode::kTypeMismatch, "stable ABI array element must be numeric",
                              field_path + "." + std::to_string(i), "Use finite float64 values.");
        }
        auto status = writer.f64(value[i].get<double>());
        if (!status.ok()) return status;
    }
    return Status::Ok();
}

[[nodiscard]] Result<Json> read_f64_array(BinaryReader& reader, std::size_t max_elements,
                                          std::string field_path) {
    auto count = reader.u32();
    if (count.is_error()) return Result<Json>::Error(count.status());
    if (count.value() > max_elements) {
        return Result<Json>::Error(
            wire_error(ErrorCode::kResourceExhausted, "stable ABI array exceeds element limit",
                       std::move(field_path), "Reject oversized payloads before decoding."));
    }
    Json out = Json::array();
    for (std::uint32_t i = 0; i < count.value(); ++i) {
        auto value = reader.f64();
        if (value.is_error()) return Result<Json>::Error(value.status());
        out.push_back(value.value());
    }
    return Result<Json>::Ok(std::move(out));
}

[[nodiscard]] std::string decode_payload_json_object(
    const artifact::ArtifactDescriptor& descriptor) {
    return artifact::artifact_descriptor_to_json(descriptor);
}

}  // namespace

void BinaryWriter::u8(std::uint8_t value) { data_.push_back(value); }

void BinaryWriter::bool_value(bool value) { u8(value ? 1U : 0U); }

void BinaryWriter::u32(std::uint32_t value) {
    for (int shift = 0; shift < 32; shift += 8) {
        data_.push_back(static_cast<std::uint8_t>((value >> shift) & 0xffU));
    }
}

void BinaryWriter::u64(std::uint64_t value) {
    for (int shift = 0; shift < 64; shift += 8) {
        data_.push_back(static_cast<std::uint8_t>((value >> shift) & 0xffU));
    }
}

void BinaryWriter::i64(std::int64_t value) { u64(static_cast<std::uint64_t>(value)); }

Status BinaryWriter::f64(double value) {
    if (!std::isfinite(value)) {
        return wire_error(ErrorCode::kInvalidArgument, "stable ABI float64 must be finite",
                          "float64", "Do not encode NaN or Infinity in stable payloads.");
    }
    static_assert(sizeof(double) == sizeof(std::uint64_t));
    std::uint64_t encoded = 0;
    std::memcpy(&encoded, &value, sizeof(encoded));
    u64(encoded);
    return Status::Ok();
}

Status BinaryWriter::raw(const std::uint8_t* data, std::size_t len) {
    if (len == 0) return Status::Ok();
    if (data == nullptr) {
        return wire_error(ErrorCode::kInvalidArgument, "stable ABI raw data pointer is null", "raw",
                          "Pass a valid data pointer or zero length.");
    }
    data_.insert(data_.end(), data, data + len);
    return Status::Ok();
}

Status BinaryWriter::bytes_value(const std::vector<std::uint8_t>& value) {
    if (value.size() > std::numeric_limits<std::uint32_t>::max()) {
        return wire_error(ErrorCode::kResourceExhausted,
                          "stable ABI bytes field exceeds u32 length", "bytes",
                          "Use SharedArtifact for large byte buffers.");
    }
    u32(static_cast<std::uint32_t>(value.size()));
    return raw(value.data(), value.size());
}

Status BinaryWriter::string_value(std::string_view value) {
    if (value.size() > std::numeric_limits<std::uint32_t>::max()) {
        return wire_error(ErrorCode::kResourceExhausted,
                          "stable ABI string field exceeds u32 length", "string",
                          "Use ArtifactDescriptor for large data.");
    }
    u32(static_cast<std::uint32_t>(value.size()));
    return raw(reinterpret_cast<const std::uint8_t*>(value.data()), value.size());
}

BinaryReader::BinaryReader(const std::uint8_t* data, std::size_t len) noexcept
    : data_(data), len_(len) {}

BinaryReader::BinaryReader(const std::vector<std::uint8_t>& data) noexcept
    : BinaryReader(data.data(), data.size()) {}

std::size_t BinaryReader::remaining() const noexcept { return len_ - offset_; }

bool BinaryReader::done() const noexcept { return offset_ == len_; }

Status BinaryReader::require(std::size_t need) const {
    if (data_ == nullptr && need > 0) {
        return wire_error(ErrorCode::kInvalidArgument, "stable ABI reader data pointer is null",
                          "reader", "Pass a valid data buffer.");
    }
    if (need > remaining()) {
        return wire_error(ErrorCode::kParseError, "stable ABI payload is truncated", "payload",
                          "Reject truncated payload bytes.");
    }
    return Status::Ok();
}

Result<std::uint8_t> BinaryReader::u8() {
    auto status = require(1);
    if (!status.ok()) return Result<std::uint8_t>::Error(std::move(status));
    return Result<std::uint8_t>::Ok(data_[offset_++]);
}

Result<bool> BinaryReader::bool_value() {
    auto value = u8();
    if (value.is_error()) return Result<bool>::Error(value.status());
    if (value.value() > 1U) {
        return Result<bool>::Error(wire_error(ErrorCode::kParseError,
                                              "stable ABI bool field is invalid", "bool",
                                              "Bool fields must be encoded as 0 or 1."));
    }
    return Result<bool>::Ok(value.value() != 0U);
}

Result<std::uint32_t> BinaryReader::u32() {
    auto status = require(4);
    if (!status.ok()) return Result<std::uint32_t>::Error(std::move(status));
    std::uint32_t value = 0;
    for (int shift = 0; shift < 32; shift += 8) {
        value |= static_cast<std::uint32_t>(data_[offset_++]) << shift;
    }
    return Result<std::uint32_t>::Ok(value);
}

Result<std::uint64_t> BinaryReader::u64() {
    auto status = require(8);
    if (!status.ok()) return Result<std::uint64_t>::Error(std::move(status));
    std::uint64_t value = 0;
    for (int shift = 0; shift < 64; shift += 8) {
        value |= static_cast<std::uint64_t>(data_[offset_++]) << shift;
    }
    return Result<std::uint64_t>::Ok(value);
}

Result<std::int64_t> BinaryReader::i64() {
    auto value = u64();
    if (value.is_error()) return Result<std::int64_t>::Error(value.status());
    return Result<std::int64_t>::Ok(static_cast<std::int64_t>(value.value()));
}

Result<double> BinaryReader::f64() {
    auto raw = u64();
    if (raw.is_error()) return Result<double>::Error(raw.status());
    double value = 0.0;
    const auto bits = raw.value();
    std::memcpy(&value, &bits, sizeof(value));
    if (!std::isfinite(value)) {
        return Result<double>::Error(wire_error(ErrorCode::kParseError,
                                                "stable ABI float64 is not finite", "float64",
                                                "Reject NaN and Infinity in stable payloads."));
    }
    return Result<double>::Ok(value);
}

Result<std::vector<std::uint8_t>> BinaryReader::bytes_value(std::size_t max_size) {
    auto size = u32();
    if (size.is_error()) return Result<std::vector<std::uint8_t>>::Error(size.status());
    if (size.value() > max_size) {
        return Result<std::vector<std::uint8_t>>::Error(
            wire_error(ErrorCode::kResourceExhausted, "stable ABI bytes field exceeds limit",
                       "bytes", "Reject oversized payloads before allocation."));
    }
    auto status = require(size.value());
    if (!status.ok()) return Result<std::vector<std::uint8_t>>::Error(std::move(status));
    std::vector<std::uint8_t> out(data_ + offset_, data_ + offset_ + size.value());
    offset_ += size.value();
    return Result<std::vector<std::uint8_t>>::Ok(std::move(out));
}

Result<std::string> BinaryReader::string_value(std::size_t max_size) {
    auto bytes = bytes_value(max_size);
    if (bytes.is_error()) return Result<std::string>::Error(bytes.status());
    auto& value = bytes.value();
    if (std::find(value.begin(), value.end(), '\0') != value.end()) {
        return Result<std::string>::Error(wire_error(ErrorCode::kParseError,
                                                     "stable ABI string contains NUL", "string",
                                                     "Reject strings with embedded NUL bytes."));
    }
    return Result<std::string>::Ok(std::string(value.begin(), value.end()));
}

Status BinaryReader::require_done() const {
    if (!done()) {
        return wire_error(ErrorCode::kParseError, "stable ABI payload has trailing bytes",
                          "payload", "Decode exactly the bytes declared by the payload schema.");
    }
    return Status::Ok();
}

bool PayloadEnvelope::uses_inline_payload() const noexcept {
    return transport == kInlineBase64Transport;
}

bool PayloadEnvelope::uses_shared_artifact() const noexcept {
    return transport == kSharedArtifactTransport;
}

std::string stable_abi_status_location() { return "wire.stable_abi"; }

Status validate_payload_envelope(const PayloadEnvelope& envelope) {
    if (envelope.envelope_version != kPayloadEnvelopeVersion ||
        envelope.stable_abi_version != kStableAbiVersion ||
        envelope.encoding != kStablePayloadEncoding) {
        return wire_error(ErrorCode::kPluginVersionMismatch,
                          "stable payload envelope version is unsupported", "stable_abi_version",
                          "Use openocean.stable_abi.v1 and openocean.stable_payload.v1.");
    }
    if (envelope.schema_id.empty() || envelope.schema_version.empty() ||
        envelope.message_name.empty() || envelope.interface_hash.empty() ||
        envelope.payload_digest.empty()) {
        return wire_error(ErrorCode::kInvalidArgument,
                          "stable payload envelope is missing identity facts", "payload_envelope",
                          "Record schema, message, interface hash, and payload digest.");
    }
    if (contains_nul(envelope.schema_id) || contains_nul(envelope.schema_version) ||
        contains_nul(envelope.message_name) || contains_nul(envelope.interface_hash) ||
        contains_nul(envelope.payload_digest)) {
        return wire_error(ErrorCode::kInvalidArgument, "stable payload envelope contains NUL",
                          "payload_envelope", "Remove embedded NUL bytes from envelope strings.");
    }
    if (envelope.uses_inline_payload()) {
        if (envelope.inline_payload.empty()) {
            return wire_error(ErrorCode::kInvalidArgument,
                              "stable payload envelope has empty inline payload", "inline_payload",
                              "Encode payload bytes before creating the envelope.");
        }
        const auto digest = payload_digest_for_bytes(envelope.inline_payload);
        if (digest != envelope.payload_digest) {
            return wire_error(ErrorCode::kCacheCorrupt, "stable payload digest mismatch",
                              "payload_digest", "Re-encode or reject the payload envelope.");
        }
        return Status::Ok();
    }
    if (envelope.uses_shared_artifact()) {
        if (envelope.shared_artifact.artifact.digest.empty()) {
            return wire_error(ErrorCode::kInvalidArgument,
                              "shared payload envelope is missing artifact digest",
                              "shared_artifact", "Attach a committed ArtifactDescriptor.");
        }
        return Status::Ok();
    }
    return wire_error(ErrorCode::kInvalidArgument, "stable payload transport is unsupported",
                      "transport", "Use inline_base64 or shared_artifact.");
}

nlohmann::ordered_json canonical_payload_schema_object(const contracts::PayloadSchema& schema) {
    Json root;
    root["format"] = "openocean.payload_schema.canonical.v1";
    root["schema_id"] = schema.schema_id;
    root["schema_version"] = schema.schema_version;
    if (!schema.contract_package_closure.empty())
        root["contract_package_closure"] = schema.contract_package_closure;
    root["fields"] = Json::array();
    for (const auto& field : schema.fields) {
        root["fields"].push_back(field_to_canonical_json(field));
    }
    return root;
}

std::string canonical_payload_schema_json(const contracts::PayloadSchema& schema) {
    return canonical_payload_schema_object(schema).dump();
}

std::string interface_hash_for_schema(const contracts::PayloadSchema& schema) {
    return hash_with_prefix("openocean.interface_hash.v1", canonical_payload_schema_json(schema));
}

std::string payload_digest_for_bytes(const std::vector<std::uint8_t>& payload) {
    return hash_bytes_with_prefix("openocean.stable_payload.v1", payload);
}

[[nodiscard]] const Json* value_at_field_path(const Json& root, std::string_view path) {
    const Json* cursor = &root;
    std::size_t begin = 0;
    while (begin < path.size()) {
        const auto end = path.find('.', begin);
        const auto part =
            path.substr(begin, end == std::string_view::npos ? path.size() - begin : end - begin);
        if (part.empty() || !cursor->is_object()) return nullptr;
        const auto it = cursor->find(std::string(part));
        if (it == cursor->end()) return nullptr;
        cursor = &(*it);
        if (end == std::string_view::npos) return cursor;
        begin = end + 1;
    }
    return nullptr;
}

[[nodiscard]] Status set_value_at_field_path(Json& root, std::string_view path, Json value) {
    Json* cursor = &root;
    std::size_t begin = 0;
    while (begin < path.size()) {
        const auto end = path.find('.', begin);
        const auto part =
            path.substr(begin, end == std::string_view::npos ? path.size() - begin : end - begin);
        if (part.empty()) {
            return wire_error(ErrorCode::kSchemaViolation,
                              "stable ABI field path contains an empty segment", std::string(path),
                              "Use dot-separated non-empty field identifiers.");
        }
        if (end == std::string_view::npos) {
            (*cursor)[std::string(part)] = std::move(value);
            return Status::Ok();
        }
        auto& child = (*cursor)[std::string(part)];
        if (child.is_null()) child = Json::object();
        if (!child.is_object()) {
            return wire_error(ErrorCode::kSchemaViolation,
                              "stable ABI field paths have a scalar/object prefix conflict",
                              std::string(path),
                              "Do not declare both a scalar field and nested fields below it.");
        }
        cursor = &child;
        begin = end + 1;
    }
    return wire_error(ErrorCode::kSchemaViolation, "stable ABI field path is empty",
                      "schema.fields", "Declare a non-empty field id.");
}

Result<std::vector<std::uint8_t>> encode_json_payload(const contracts::PayloadSchema& schema,
                                                      std::string_view text,
                                                      const BinaryCodecLimits& limits) {
    auto parsed = parse_wire_json(text, limits.max_json_bytes);
    if (!parsed.ok()) return Result<std::vector<std::uint8_t>>::Error(parsed.status());
    return encode_payload_object(schema, parsed.value(), limits);
}

Result<std::vector<std::uint8_t>> encode_payload_object(const contracts::PayloadSchema& schema,
                                                        const Json& root,
                                                        const BinaryCodecLimits& limits) {
    auto schema_validation = schema.validate();
    if (!schema_validation.ok()) {
        return Result<std::vector<std::uint8_t>>::Error(
            wire_error(ErrorCode::kSchemaViolation, "stable ABI payload schema is invalid",
                       schema_validation.diagnostics.empty()
                           ? "schema"
                           : schema_validation.diagnostics.front().field_path,
                       "Fix the payload schema before encoding."));
    }
    auto object_status =
        io::validate_json(nlohmann::json(root), {.max_bytes = limits.max_json_bytes});
    if (!object_status.ok()) return Result<std::vector<std::uint8_t>>::Error(object_status);
    if (!root.is_object())
        return Result<std::vector<std::uint8_t>>::Error(ErrorCode::kTypeMismatch,
                                                        "payload must be an object");

    if (!schema.contract_package_closure.empty()) {
        auto registry =
            contracts::DomainContractRegistry::from_descriptors(schema.contract_package_closure);
        if (!registry.ok()) return Result<std::vector<std::uint8_t>>::Error(registry.status());
        auto status =
            registry.value().validate_value(schema.schema_id, schema.schema_version, root);
        if (!status.ok()) return Result<std::vector<std::uint8_t>>::Error(status);
    }
    BinaryWriter writer;
    auto header_status = writer.string_value(std::string(kStablePayloadEncoding));
    if (!header_status.ok())
        return Result<std::vector<std::uint8_t>>::Error(std::move(header_status));
    header_status = writer.string_value(schema.schema_id);
    if (!header_status.ok())
        return Result<std::vector<std::uint8_t>>::Error(std::move(header_status));
    header_status = writer.string_value(schema.schema_version);
    if (!header_status.ok())
        return Result<std::vector<std::uint8_t>>::Error(std::move(header_status));
    writer.u32(static_cast<std::uint32_t>(schema.fields.size()));

    for (const auto& field : schema.fields) {
        const auto* value = value_at_field_path(root, field.id);
        const bool present = value != nullptr && !value->is_null();
        if (!present && field.required) {
            return Result<std::vector<std::uint8_t>>::Error(
                wire_error(ErrorCode::kFieldMissing, "stable ABI required field is missing",
                           field.id, "Provide all required payload fields."));
        }
        writer.bool_value(present);
        if (!present) continue;

        switch (field.type) {
            case contracts::PayloadValueType::kString: {
                if (!value->is_string()) {
                    return Result<std::vector<std::uint8_t>>::Error(
                        wire_error(ErrorCode::kTypeMismatch, "stable ABI field must be a string",
                                   field.id, "Pass a JSON string."));
                }
                auto status = write_string_checked(writer, value->get<std::string>(),
                                                   limits.max_string_bytes, field.id);
                if (!status.ok())
                    return Result<std::vector<std::uint8_t>>::Error(std::move(status));
                break;
            }
            case contracts::PayloadValueType::kFloat64: {
                if (!value->is_number()) {
                    return Result<std::vector<std::uint8_t>>::Error(
                        wire_error(ErrorCode::kTypeMismatch, "stable ABI field must be numeric",
                                   field.id, "Pass a finite float64 JSON number."));
                }
                auto status = writer.f64(value->get<double>());
                if (!status.ok())
                    return Result<std::vector<std::uint8_t>>::Error(std::move(status));
                break;
            }
            case contracts::PayloadValueType::kInt64: {
                if (!value->is_number_integer()) {
                    return Result<std::vector<std::uint8_t>>::Error(
                        wire_error(ErrorCode::kTypeMismatch, "stable ABI field must be int64",
                                   field.id, "Pass a JSON integer."));
                }
                writer.i64(value->get<std::int64_t>());
                break;
            }
            case contracts::PayloadValueType::kBool: {
                if (!value->is_boolean()) {
                    return Result<std::vector<std::uint8_t>>::Error(
                        wire_error(ErrorCode::kTypeMismatch, "stable ABI field must be bool",
                                   field.id, "Pass a JSON boolean."));
                }
                writer.bool_value(value->get<bool>());
                break;
            }
            case contracts::PayloadValueType::kJson: {
                const auto text = value->dump();
                if (text.size() > limits.max_json_bytes) {
                    return Result<std::vector<std::uint8_t>>::Error(wire_error(
                        ErrorCode::kResourceExhausted, "stable ABI json field exceeds byte limit",
                        field.id, "Use ArtifactDescriptor for large JSON-like payloads."));
                }
                auto status = writer.string_value(text);
                if (!status.ok())
                    return Result<std::vector<std::uint8_t>>::Error(std::move(status));
                break;
            }
            case contracts::PayloadValueType::kArrayFloat64:
            case contracts::PayloadValueType::kTensorFloat64: {
                auto status = write_f64_array(writer, *value, limits.max_array_elements, field.id);
                if (!status.ok())
                    return Result<std::vector<std::uint8_t>>::Error(std::move(status));
                if (field.type == contracts::PayloadValueType::kTensorFloat64 &&
                    !field.shape.empty()) {
                    std::uint64_t expected = 1;
                    for (const auto dim : field.shape) {
                        if (dim <= 0) {
                            return Result<std::vector<std::uint8_t>>::Error(wire_error(
                                ErrorCode::kSchemaViolation, "stable ABI tensor shape is invalid",
                                field.id, "Use positive tensor dimensions."));
                        }
                        expected *= static_cast<std::uint64_t>(dim);
                    }
                    if (value->size() != expected) {
                        return Result<std::vector<std::uint8_t>>::Error(wire_error(
                            ErrorCode::kTypeMismatch,
                            "stable ABI tensor element count does not match shape", field.id,
                            "Pass a flattened tensor matching the schema shape."));
                    }
                }
                break;
            }
            case contracts::PayloadValueType::kArtifactRef: {
                if (!value->is_object()) {
                    return Result<std::vector<std::uint8_t>>::Error(
                        wire_error(ErrorCode::kTypeMismatch,
                                   "stable ABI artifact_ref must be an ArtifactDescriptor object",
                                   field.id, "Pass an artifact descriptor JSON object."));
                }
                const auto descriptor = artifact::artifact_descriptor_from_json_object(*value);
                if (descriptor.is_error()) {
                    return Result<std::vector<std::uint8_t>>::Error(descriptor.status());
                }
                auto status = writer.string_value(decode_payload_json_object(descriptor.value()));
                if (!status.ok())
                    return Result<std::vector<std::uint8_t>>::Error(std::move(status));
                break;
            }
            case contracts::PayloadValueType::kUnknown:
                return Result<std::vector<std::uint8_t>>::Error(wire_error(
                    ErrorCode::kSchemaViolation, "stable ABI cannot encode unknown payload type",
                    field.id, "Use a supported payload type."));
        }
    }
    if (writer.bytes().size() > limits.max_bytes)
        return Result<std::vector<std::uint8_t>>::Error(ErrorCode::kResourceExhausted,
                                                        "Stable payload byte budget exceeded");
    return Result<std::vector<std::uint8_t>>::Ok(writer.take());
}

Result<std::string> decode_json_payload(const contracts::PayloadSchema& schema,
                                        const std::vector<std::uint8_t>& bytes,
                                        const BinaryCodecLimits& limits) {
    auto decoded = decode_payload_object(schema, bytes, limits);
    if (!decoded.ok()) return Result<std::string>::Error(decoded.status());
    return Result<std::string>::Ok(decoded.value().dump());
}

Result<Json> decode_payload_object(const contracts::PayloadSchema& schema,
                                   const std::vector<std::uint8_t>& payload,
                                   const BinaryCodecLimits& limits) {
    if (payload.size() > limits.max_bytes)
        return Result<Json>::Error(ErrorCode::kResourceExhausted,
                                   "Stable payload byte budget exceeded");
    BinaryReader reader(payload);
    auto encoding = reader.string_value(limits.max_string_bytes);
    if (encoding.is_error()) return Result<Json>::Error(encoding.status());
    auto schema_id = reader.string_value(limits.max_string_bytes);
    if (schema_id.is_error()) return Result<Json>::Error(schema_id.status());
    auto schema_version = reader.string_value(limits.max_string_bytes);
    if (schema_version.is_error()) return Result<Json>::Error(schema_version.status());
    auto field_count = reader.u32();
    if (field_count.is_error()) return Result<Json>::Error(field_count.status());

    if (encoding.value() != kStablePayloadEncoding || schema_id.value() != schema.schema_id ||
        schema_version.value() != schema.schema_version ||
        field_count.value() != schema.fields.size()) {
        return Result<Json>::Error(wire_error(
            ErrorCode::kPluginVersionMismatch, "stable ABI payload header does not match schema",
            "payload.header", "Decode with the exact schema used for encoding."));
    }

    Json out = Json::object();
    for (const auto& field : schema.fields) {
        auto present = reader.bool_value();
        if (present.is_error()) return Result<Json>::Error(present.status());
        if (!present.value()) {
            if (field.required)
                return Result<Json>::Error(
                    wire_error(ErrorCode::kFieldMissing, "stable ABI required field is absent",
                               field.id, "Reject incomplete binary payloads."));
            continue;
        }

        const auto publish = [&](Json value) -> Status {
            return set_value_at_field_path(out, field.id, std::move(value));
        };

        switch (field.type) {
            case contracts::PayloadValueType::kString: {
                auto value = reader.string_value(limits.max_string_bytes);
                if (value.is_error()) return Result<Json>::Error(value.status());
                auto status = publish(value.value());
                if (!status.ok()) return Result<Json>::Error(std::move(status));
                break;
            }
            case contracts::PayloadValueType::kFloat64: {
                auto value = reader.f64();
                if (value.is_error()) return Result<Json>::Error(value.status());
                auto status = publish(value.value());
                if (!status.ok()) return Result<Json>::Error(std::move(status));
                break;
            }
            case contracts::PayloadValueType::kInt64: {
                auto value = reader.i64();
                if (value.is_error()) return Result<Json>::Error(value.status());
                auto status = publish(value.value());
                if (!status.ok()) return Result<Json>::Error(std::move(status));
                break;
            }
            case contracts::PayloadValueType::kBool: {
                auto value = reader.bool_value();
                if (value.is_error()) return Result<Json>::Error(value.status());
                auto status = publish(value.value());
                if (!status.ok()) return Result<Json>::Error(std::move(status));
                break;
            }
            case contracts::PayloadValueType::kJson: {
                auto text = reader.string_value(limits.max_json_bytes);
                if (text.is_error()) return Result<Json>::Error(text.status());
                auto checked = parse_wire_json(text.value(), limits.max_json_bytes);
                if (!checked.ok()) return Result<Json>::Error(checked.status());
                auto value = std::move(checked).value();
                if (value.is_discarded()) {
                    return Result<Json>::Error(
                        wire_error(ErrorCode::kJsonSyntax, "stable ABI json field is invalid",
                                   field.id, "Reject corrupted JSON field bytes."));
                }
                auto status = publish(std::move(value));
                if (!status.ok()) return Result<Json>::Error(std::move(status));
                break;
            }
            case contracts::PayloadValueType::kArrayFloat64:
            case contracts::PayloadValueType::kTensorFloat64: {
                auto value = read_f64_array(reader, limits.max_array_elements, field.id);
                if (value.is_error()) return Result<Json>::Error(value.status());
                auto status = publish(std::move(value).value());
                if (!status.ok()) return Result<Json>::Error(std::move(status));
                break;
            }
            case contracts::PayloadValueType::kArtifactRef: {
                auto text = reader.string_value(limits.max_json_bytes);
                if (text.is_error()) return Result<Json>::Error(text.status());
                auto checked = parse_wire_json(text.value(), limits.max_json_bytes);
                if (!checked.ok()) return Result<Json>::Error(checked.status());
                auto value = std::move(checked).value();
                if (value.is_discarded()) {
                    return Result<Json>::Error(wire_error(
                        ErrorCode::kJsonSyntax, "stable ABI artifact_ref field is invalid",
                        field.id, "Reject corrupted ArtifactDescriptor bytes."));
                }
                auto status = publish(std::move(value));
                if (!status.ok()) return Result<Json>::Error(std::move(status));
                break;
            }
            case contracts::PayloadValueType::kUnknown:
                return Result<Json>::Error(wire_error(
                    ErrorCode::kSchemaViolation, "stable ABI cannot decode unknown payload type",
                    field.id, "Use a supported payload type."));
        }
    }
    auto done = reader.require_done();
    if (!done.ok()) return Result<Json>::Error(std::move(done));
    if (!schema.contract_package_closure.empty()) {
        auto registry =
            contracts::DomainContractRegistry::from_descriptors(schema.contract_package_closure);
        if (!registry.ok()) return Result<Json>::Error(registry.status());
        auto status = registry.value().validate_value(schema.schema_id, schema.schema_version, out);
        if (!status.ok()) return Result<Json>::Error(status);
    }
    return Result<Json>::Ok(std::move(out));
}

Result<PayloadEnvelope> make_inline_payload_envelope(const contracts::PayloadSchema& schema,
                                                     std::string message_name,
                                                     std::string_view text,
                                                     const BinaryCodecLimits& limits) {
    auto parsed = parse_wire_json(text, limits.max_json_bytes);
    if (!parsed.ok()) return Result<PayloadEnvelope>::Error(parsed.status());
    return make_inline_payload_envelope_object(schema, std::move(message_name), parsed.value(),
                                               limits);
}

Result<PayloadEnvelope> make_inline_payload_envelope_object(const contracts::PayloadSchema& schema,
                                                            std::string message_name,
                                                            const Json& value,
                                                            const BinaryCodecLimits& limits) {
    auto encoded = encode_payload_object(schema, value, limits);
    if (encoded.is_error()) return Result<PayloadEnvelope>::Error(encoded.status());
    PayloadEnvelope envelope;
    envelope.schema_id = schema.schema_id;
    envelope.schema_version = schema.schema_version;
    envelope.message_name = std::move(message_name);
    envelope.interface_hash = interface_hash_for_schema(schema);
    envelope.inline_payload = std::move(encoded).value();
    envelope.payload_digest = payload_digest_for_bytes(envelope.inline_payload);
    auto validation = validate_payload_envelope(envelope);
    if (!validation.ok()) return Result<PayloadEnvelope>::Error(std::move(validation));
    return Result<PayloadEnvelope>::Ok(std::move(envelope));
}

std::string payload_envelope_to_json(const PayloadEnvelope& envelope) {
    return payload_envelope_to_json_object(envelope).dump();
}
Json payload_envelope_to_json_object(const PayloadEnvelope& envelope) {
    Json j;
    j["kind"] = std::string(kPayloadEnvelopeKind);
    j["envelope_version"] = envelope.envelope_version;
    j["stable_abi_version"] = envelope.stable_abi_version;
    j["encoding"] = envelope.encoding;
    j["schema_id"] = envelope.schema_id;
    j["schema_version"] = envelope.schema_version;
    j["message_name"] = envelope.message_name;
    j["interface_hash"] = envelope.interface_hash;
    j["payload_digest"] = envelope.payload_digest;
    j["transport"] = envelope.transport;
    if (envelope.uses_inline_payload()) {
        j["inline_base64"] = base64_encode(envelope.inline_payload);
    } else if (envelope.uses_shared_artifact()) {
        j["shared_artifact"] =
            artifact::artifact_descriptor_to_json_object(envelope.shared_artifact);
    }
    return j;
}

Result<PayloadEnvelope> payload_envelope_from_json(std::string_view text) {
    auto parsed = parse_wire_json(text);
    if (!parsed.ok()) return Result<PayloadEnvelope>::Error(parsed.status());
    return payload_envelope_from_json_object(parsed.value());
}
Result<PayloadEnvelope> payload_envelope_from_json_object(const Json& parsed) try {
    auto status = io::validate_json(nlohmann::json(parsed));
    if (!status.ok()) return Result<PayloadEnvelope>::Error(status);
    if (parsed.is_discarded() || !parsed.is_object() ||
        parsed.value("kind", "") != kPayloadEnvelopeKind) {
        return Result<PayloadEnvelope>::Error(
            wire_error(ErrorCode::kJsonSyntax, "stable ABI payload envelope JSON is invalid",
                       "payload_envelope", "Pass a PayloadEnvelope JSON object."));
    }
    PayloadEnvelope envelope;
    envelope.envelope_version = parsed.value("envelope_version", 0U);
    envelope.stable_abi_version = parsed.value("stable_abi_version", "");
    envelope.encoding = parsed.value("encoding", "");
    envelope.schema_id = parsed.value("schema_id", "");
    envelope.schema_version = parsed.value("schema_version", "");
    envelope.message_name = parsed.value("message_name", "");
    envelope.interface_hash = parsed.value("interface_hash", "");
    envelope.payload_digest = parsed.value("payload_digest", "");
    envelope.transport = parsed.value("transport", "");
    if (envelope.uses_inline_payload()) {
        auto decoded = base64_decode(parsed.value("inline_base64", ""));
        if (decoded.is_error()) return Result<PayloadEnvelope>::Error(decoded.status());
        envelope.inline_payload = std::move(decoded).value();
    } else if (envelope.uses_shared_artifact()) {
        auto descriptor_json = parsed.find("shared_artifact");
        if (descriptor_json == parsed.end() || !descriptor_json->is_object()) {
            return Result<PayloadEnvelope>::Error(wire_error(
                ErrorCode::kFieldMissing, "stable ABI shared payload envelope lacks descriptor",
                "shared_artifact", "Attach an ArtifactDescriptor object."));
        }
        auto descriptor = artifact::artifact_descriptor_from_json_object(*descriptor_json);
        if (descriptor.is_error()) return Result<PayloadEnvelope>::Error(descriptor.status());
        envelope.shared_artifact = std::move(descriptor).value();
    }
    auto validation = validate_payload_envelope(envelope);
    if (!validation.ok()) return Result<PayloadEnvelope>::Error(std::move(validation));
    return Result<PayloadEnvelope>::Ok(std::move(envelope));
} catch (const std::exception& e) {
    return Result<PayloadEnvelope>::Error(ErrorCode::kParseError, e.what());
}

std::string base64_encode(const std::vector<std::uint8_t>& bytes) {
    static constexpr char kTable[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve(((bytes.size() + 2U) / 3U) * 4U);
    for (std::size_t i = 0; i < bytes.size(); i += 3U) {
        const std::uint32_t b0 = bytes[i];
        const std::uint32_t b1 = (i + 1U < bytes.size()) ? bytes.at(i + 1U) : 0U;
        const std::uint32_t b2 = (i + 2U < bytes.size()) ? bytes.at(i + 2U) : 0U;
        const std::uint32_t triple = (b0 << 16U) | (b1 << 8U) | b2;
        out.push_back(kTable[(triple >> 18U) & 0x3fU]);
        out.push_back(kTable[(triple >> 12U) & 0x3fU]);
        out.push_back(i + 1U < bytes.size() ? kTable[(triple >> 6U) & 0x3fU] : '=');
        out.push_back(i + 2U < bytes.size() ? kTable[triple & 0x3fU] : '=');
    }
    return out;
}

Result<std::vector<std::uint8_t>> base64_decode(std::string_view text) {
    if (text.size() % 4U != 0U) {
        return Result<std::vector<std::uint8_t>>::Error(
            wire_error(ErrorCode::kParseError, "base64 payload length is invalid", "inline_base64",
                       "Use padded base64 for inline payloads."));
    }
    auto decode_char = [](char ch) -> int {
        if (ch >= 'A' && ch <= 'Z') return ch - 'A';
        if (ch >= 'a' && ch <= 'z') return ch - 'a' + 26;
        if (ch >= '0' && ch <= '9') return ch - '0' + 52;
        if (ch == '+') return 62;
        if (ch == '/') return 63;
        if (ch == '=') return -2;
        return -1;
    };

    std::vector<std::uint8_t> out;
    out.reserve((text.size() / 4U) * 3U);
    for (std::size_t i = 0; i < text.size(); i += 4U) {
        const int c0 = decode_char(text[i]);
        const int c1 = decode_char(text[i + 1U]);
        const int c2 = decode_char(text[i + 2U]);
        const int c3 = decode_char(text[i + 3U]);
        if (c0 < 0 || c1 < 0 || c2 == -1 || c3 == -1) {
            return Result<std::vector<std::uint8_t>>::Error(
                wire_error(ErrorCode::kParseError, "base64 payload contains invalid characters",
                           "inline_base64", "Use standard base64 characters."));
        }
        const std::uint32_t triple = (static_cast<std::uint32_t>(c0) << 18U) |
                                     (static_cast<std::uint32_t>(c1) << 12U) |
                                     (static_cast<std::uint32_t>(c2 < 0 ? 0 : c2) << 6U) |
                                     static_cast<std::uint32_t>(c3 < 0 ? 0 : c3);
        out.push_back(static_cast<std::uint8_t>((triple >> 16U) & 0xffU));
        if (c2 != -2) out.push_back(static_cast<std::uint8_t>((triple >> 8U) & 0xffU));
        if (c3 != -2) out.push_back(static_cast<std::uint8_t>(triple & 0xffU));
    }
    return Result<std::vector<std::uint8_t>>::Ok(std::move(out));
}

}  // namespace openocean::wire
