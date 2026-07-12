#pragma once

#include "openocean/base/result.hpp"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace openocean::resource {

class ResourceManager;

struct FailureArtifactLimits {
    std::size_t max_files = 256;
    std::uint64_t max_total_bytes = 64U * 1024U * 1024U;
};

enum class FailureArtifactOutcome : std::uint8_t {
    kCopied = 0,
    kSkipped,
    kError,
};

struct FailureArtifactItem {
    std::filesystem::path source_relative_path;
    std::filesystem::path materialized_relative_path;
    std::uint64_t size_bytes = 0;
    std::string digest;
    FailureArtifactOutcome outcome = FailureArtifactOutcome::kSkipped;
    std::string message;
};

struct FailureArtifactReport {
    std::filesystem::path artifact_root;
    std::filesystem::path manifest_path;
    std::vector<FailureArtifactItem> items;
    std::size_t copied_files = 0;
    std::size_t skipped_files = 0;
    std::size_t error_files = 0;
    std::uint64_t copied_bytes = 0;
};

class FailureArtifactMaterializer {
public:
    explicit FailureArtifactMaterializer(FailureArtifactLimits limits = {});

    [[nodiscard]] Result<FailureArtifactReport> materialize(
        const std::vector<std::filesystem::path>& source_roots,
        const std::filesystem::path& artifact_root) const;

private:
    FailureArtifactLimits limits_;
};

[[nodiscard]] Result<FailureArtifactReport> finalize_failure_resources(
    ResourceManager& manager,
    const std::filesystem::path& artifact_root,
    FailureArtifactLimits limits = {});

}  // namespace openocean::resource
