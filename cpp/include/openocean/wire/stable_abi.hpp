#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "openocean/artifact/artifact_transport.hpp"
#include "openocean/base/result.hpp"
#include "openocean/base/status.hpp"
#include "openocean/contracts/payload_schema.hpp"

namespace openocean::wire {

inline constexpr std::string_view kStableAbiVersion = "openocean.stable_abi.v1";
inline constexpr std::string_view kStablePayloadEncoding = "openocean.stable_payload.v1";
inline constexpr std::string_view kPayloadEnvelopeKind = "openocean.payload_envelope";
inline constexpr std::uint32_t kPayloadEnvelopeVersion = 1;
inline constexpr std::string_view kInlineBase64Transport = "inline_base64";
inline constexpr std::string_view kSharedArtifactTransport = "shared_artifact";

struct BinaryCodecLimits {
    std::size_t max_string_bytes = 1024U * 1024U;
    std::size_t max_bytes = 16U * 1024U * 1024U;
    std::size_t max_json_bytes = 1024U * 1024U;
    std::size_t max_array_elements = 1024U * 1024U;
};

class BinaryWriter {
public:
    [[nodiscard]] const std::vector<std::uint8_t>& bytes() const noexcept { return data_; }
    [[nodiscard]] std::vector<std::uint8_t> take() { return std::move(data_); }

    void u8(std::uint8_t value);
    void bool_value(bool value);
    void u32(std::uint32_t value);
    void u64(std::uint64_t value);
    void i64(std::int64_t value);
    [[nodiscard]] Status f64(double value);
    [[nodiscard]] Status raw(const std::uint8_t* data, std::size_t len);
    [[nodiscard]] Status bytes_value(const std::vector<std::uint8_t>& value);
    [[nodiscard]] Status string_value(std::string_view value);

private:
    std::vector<std::uint8_t> data_;
};

class BinaryReader {
public:
    BinaryReader(const std::uint8_t* data, std::size_t len) noexcept;
    explicit BinaryReader(const std::vector<std::uint8_t>& data) noexcept;

    [[nodiscard]] std::size_t remaining() const noexcept;
    [[nodiscard]] std::size_t offset() const noexcept { return offset_; }
    [[nodiscard]] bool done() const noexcept;

    [[nodiscard]] Result<std::uint8_t> u8();
    [[nodiscard]] Result<bool> bool_value();
    [[nodiscard]] Result<std::uint32_t> u32();
    [[nodiscard]] Result<std::uint64_t> u64();
    [[nodiscard]] Result<std::int64_t> i64();
    [[nodiscard]] Result<double> f64();
    [[nodiscard]] Result<std::vector<std::uint8_t>> bytes_value(std::size_t max_size);
    [[nodiscard]] Result<std::string> string_value(std::size_t max_size);
    [[nodiscard]] Status require_done() const;

private:
    [[nodiscard]] Status require(std::size_t need) const;

    const std::uint8_t* data_ = nullptr;
    std::size_t len_ = 0;
    std::size_t offset_ = 0;
};

struct PayloadEnvelope {
    std::uint32_t envelope_version = kPayloadEnvelopeVersion;
    std::string stable_abi_version = std::string(kStableAbiVersion);
    std::string encoding = std::string(kStablePayloadEncoding);
    std::string schema_id;
    std::string schema_version;
    std::string message_name;
    std::string interface_hash;
    std::string payload_digest;
    std::string transport = std::string(kInlineBase64Transport);
    std::vector<std::uint8_t> inline_payload;
    artifact::ArtifactDescriptor shared_artifact;

    [[nodiscard]] bool uses_inline_payload() const noexcept;
    [[nodiscard]] bool uses_shared_artifact() const noexcept;
};

[[nodiscard]] std::string stable_abi_status_location();
[[nodiscard]] Status validate_payload_envelope(const PayloadEnvelope& envelope);
[[nodiscard]] nlohmann::ordered_json canonical_payload_schema_object(
    const contracts::PayloadSchema& schema);
[[nodiscard]] std::string canonical_payload_schema_json(const contracts::PayloadSchema& schema);
[[nodiscard]] std::string interface_hash_for_schema(const contracts::PayloadSchema& schema);
[[nodiscard]] std::string payload_digest_for_bytes(const std::vector<std::uint8_t>& payload);

[[nodiscard]] Result<std::vector<std::uint8_t>> encode_payload_object(
    const contracts::PayloadSchema& schema, const nlohmann::ordered_json& value,
    const BinaryCodecLimits& limits = {});
[[nodiscard]] Result<nlohmann::ordered_json> decode_payload_object(
    const contracts::PayloadSchema& schema, const std::vector<std::uint8_t>& bytes,
    const BinaryCodecLimits& limits = {});
[[nodiscard]] Result<PayloadEnvelope> make_inline_payload_envelope_object(
    const contracts::PayloadSchema& schema, std::string message_name,
    const nlohmann::ordered_json& value, const BinaryCodecLimits& limits = {});
[[nodiscard]] nlohmann::ordered_json payload_envelope_to_json_object(
    const PayloadEnvelope& envelope);
[[nodiscard]] Result<PayloadEnvelope> payload_envelope_from_json_object(
    const nlohmann::ordered_json& value);

[[nodiscard]] Result<std::vector<std::uint8_t>> encode_json_payload(
    const contracts::PayloadSchema& schema, std::string_view json_text,
    const BinaryCodecLimits& limits = {});
[[nodiscard]] Result<std::string> decode_json_payload(const contracts::PayloadSchema& schema,
                                                      const std::vector<std::uint8_t>& payload,
                                                      const BinaryCodecLimits& limits = {});

[[nodiscard]] Result<PayloadEnvelope> make_inline_payload_envelope(
    const contracts::PayloadSchema& schema, std::string message_name, std::string_view json_text,
    const BinaryCodecLimits& limits = {});

[[nodiscard]] std::string payload_envelope_to_json(const PayloadEnvelope& envelope);
[[nodiscard]] Result<PayloadEnvelope> payload_envelope_from_json(std::string_view json_text);

[[nodiscard]] std::string base64_encode(const std::vector<std::uint8_t>& bytes);
[[nodiscard]] Result<std::vector<std::uint8_t>> base64_decode(std::string_view text);

}  // namespace openocean::wire
