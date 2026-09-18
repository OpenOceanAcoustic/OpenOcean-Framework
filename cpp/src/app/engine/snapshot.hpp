#pragma once
#include <cstdint>
#include <map>
#include <nlohmann/json.hpp>

#include "openocean/app/openocean_engine.hpp"
#include "openocean/process/process_pool.hpp"
#include "openocean/resource/failure_artifact_materializer.hpp"
namespace openocean::app::engine {
namespace fs = std::filesystem;
using Json = nlohmann::ordered_json;
[[nodiscard]] Status ensure_directory(const fs::path& path, std::string field_path);
[[nodiscard]] Status ensure_parent(const fs::path& path, std::string field_path);
[[nodiscard]] Status write_text_atomic(const fs::path& path, const std::string& text,
                                       std::string field_path);
[[nodiscard]] Status write_report_from_snapshot(const fs::path& snapshot_path,
                                                const fs::path& report_path);
[[nodiscard]] Status append_resource_facts(const fs::path& snapshot_path,
                                           const resource::ResourceLedgerSummary& resources);
[[nodiscard]] Status append_stage_timing_facts(
    const fs::path& snapshot_path,
    const std::map<std::string, std::uint64_t>& stage_timings_us,
    bool compile_cache_hit);
[[nodiscard]] Status append_debug_facts(const fs::path& snapshot_path,
                                        const debug::DebugController& controller);
[[nodiscard]] Status append_failure_artifact_facts(const fs::path& snapshot_path,
                                                   const resource::FailureArtifactReport& report);
}  // namespace openocean::app::engine
