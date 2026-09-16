#pragma once
#include <cstdint>
#include <filesystem>
#include <nlohmann/json.hpp>

#include "openocean/base/result.hpp"
namespace openocean::resource {
// Configurable resource policy; neither physical parameters nor a process RSS sandbox.
struct PerformancePolicy {
    std::uint64_t command_queue_count = 128ULL;
    std::uint64_t command_queue_bytes = 33554432ULL;
    std::uint64_t control_queue_count = 32ULL;
    std::uint64_t control_queue_bytes = 1048576ULL;
    std::uint64_t upload_file_bytes = 134217728ULL;
    std::uint64_t upload_total_bytes = 536870912ULL;
    std::uint64_t upload_file_count = 256ULL;
    std::uint64_t cache_bytes = 10737418240ULL;
    std::uint64_t cache_entries = 50000ULL;
    std::uint64_t cache_entry_bytes = 67108864ULL;
    std::uint64_t inline_engine_bytes = 536870912ULL;
    std::uint64_t inline_run_bytes = 268435456ULL;
    std::uint64_t metadata_cache_bytes = 134217728ULL;
    std::uint64_t history_cache_bytes = 67108864ULL;
    std::uint64_t trace_cache_bytes = 67108864ULL;
    std::uint64_t compile_nodes = 10000ULL;
    std::uint64_t compile_edges = 50000ULL;
    std::uint64_t compile_bytes = 268435456ULL;
    std::uint64_t compile_timeout_ms = 30000ULL;
    std::uint64_t io_workers = 8ULL;
    std::uint64_t control_frame_bytes = 65536ULL;
    std::uint64_t control_response_bytes = 1048576ULL;
    std::uint64_t response_frame_bytes = 8388608ULL;
    std::uint64_t response_queue_bytes = 33554432ULL;
    std::uint64_t response_write_timeout_ms = 2000ULL;
    [[nodiscard]] Status validate() const;
    [[nodiscard]] nlohmann::json to_json() const;
    [[nodiscard]] static Result<PerformancePolicy> from_json(const nlohmann::json& value);
    [[nodiscard]] static Result<PerformancePolicy> load(const std::filesystem::path& path);
};
}  // namespace openocean::resource
