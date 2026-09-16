#include "python_embedded_artifacts.hpp"

#include <array>
#include <fstream>

#include "openocean/artifact/artifact_transport.hpp"
#include "openocean/hashing/sha256.hpp"
#include "openocean/io/json.hpp"
namespace openocean::python::detail {
Result<bool> validate_embedded_artifacts(const DataPayload& payload, const PythonWorkerSpec& spec,
                                         std::size_t max_bytes) try {
    auto parsed = io::parse_json(
        std::string_view(reinterpret_cast<const char*>(payload.data()), payload.size()),
        {.max_bytes = spec.max_message_bytes});
    if (!parsed.ok()) return Result<bool>::Error(parsed.status());
    std::vector<const nlohmann::json*> pending{&parsed.value()};
    bool owns_files = false;
    std::size_t total = 0;
    while (!pending.empty()) {
        const auto* item = pending.back();
        pending.pop_back();
        if (item->is_object() &&
            item->value("kind", nlohmann::json{}) == "openocean.artifact_descriptor") {
            auto decoded = artifact::artifact_descriptor_from_json_object(*item);
            if (!decoded.ok()) return Result<bool>::Error(decoded.status());
            artifact::ArtifactPathPolicy policy;
            policy.base_root = spec.staging_root;
            policy.allowed_roots = spec.allowed_artifact_roots;
            policy.allowed_roots.push_back(spec.staging_root);
            policy.require_existing_file = true;
            policy.require_size_match = true;
            auto resolved = artifact::resolve_artifact_descriptor(decoded.value(), policy);
            if (!resolved.ok()) return Result<bool>::Error(resolved.status());
            const auto& descriptor = decoded.value();
            if (descriptor.transport.kind != artifact::ArtifactTransportKind::kFile ||
                !descriptor.artifact.digest.starts_with("sha256:"))
                return Result<bool>::Error(
                    ErrorCode::kInvalidArgument,
                    "embedded worker Artifact requires file transport and SHA256");
            if (descriptor.artifact.size_bytes > max_bytes - total)
                return Result<bool>::Error(ErrorCode::kResourceExhausted,
                                           "embedded Artifact output exceeds host memory grant");
            total += static_cast<std::size_t>(descriptor.artifact.size_bytes);
            std::ifstream stream(resolved.value().resolved_path, std::ios::binary);
            hashing::Sha256 hash;
            std::array<std::uint8_t, 65536> block{};
            std::size_t size = 0;
            while (stream) {
                stream.read(reinterpret_cast<char*>(block.data()),
                            static_cast<std::streamsize>(block.size()));
                const auto count = static_cast<std::size_t>(stream.gcount());
                if (count > descriptor.artifact.size_bytes - size)
                    return Result<bool>::Error(ErrorCode::kCacheCorrupt,
                                               "embedded Artifact grew during verification");
                size += count;
                hash.update({block.data(), count});
            }
            if (!stream.eof() || size != descriptor.artifact.size_bytes ||
                hash.finalize() != descriptor.artifact.digest)
                return Result<bool>::Error(ErrorCode::kCacheCorrupt,
                                           "embedded Artifact bytes differ from descriptor");
            owns_files = true;
        } else if (item->is_array() || item->is_object()) {
            for (const auto& child : *item) pending.push_back(&child);
        }
    }
    return Result<bool>::Ok(owns_files);
} catch (const std::exception& error) {
    return Result<bool>::Error(ErrorCode::kInvalidArgument, error.what());
}
}  // namespace openocean::python::detail
