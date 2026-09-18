#pragma once
/// @file provenance_writer.hpp
/// @brief Atomic JSON writer/reader for M11 RunSnapshot provenance.

#include <filesystem>

#include "openocean/base/result.hpp"
#include "openocean/base/status.hpp"
#include "openocean/provenance/run_snapshot.hpp"

namespace openocean {
namespace provenance {

class ProvenanceWriter {
public:
    [[nodiscard]] static Status write_json(const RunSnapshot& snapshot,
                                           const std::filesystem::path& path) noexcept;

    [[nodiscard]] Result<RunSnapshot> read_json(const std::filesystem::path& path) const noexcept;
};

[[nodiscard]] Status validate_run_snapshot_for_write(const RunSnapshot& snapshot) noexcept;

}  // namespace provenance
}  // namespace openocean
