#include <cstdlib>
#include <stdexcept>

#include "host_internal.hpp"
#include "openocean/io/read_text_file.hpp"

namespace openocean::app_host {

[[nodiscard]] openocean::app::EngineConfig engine_config(const fs::path& workspace_root,
                                                         const fs::path& plugin_store_root) {
    std::error_code ec;
    auto normalized_workspace = fs::weakly_canonical(workspace_root, ec);
    if (ec) normalized_workspace = fs::absolute(workspace_root).lexically_normal();
    openocean::app::EngineConfig config;
    config.workspace_root = normalized_workspace;
    config.plugin_store_root =
        plugin_store_root.empty() ? normalized_workspace / "plugin_store" : plugin_store_root;
    config.cache_root = normalized_workspace / "cache";
    config.snapshot_root = normalized_workspace / "snapshots";
    config.report_root = normalized_workspace / "reports";
    config.process_pool_root = normalized_workspace / "process_pool";
    config.export_root = normalized_workspace / "exports";
    if (const char* policy_path = std::getenv("OPENOCEAN_PERFORMANCE_POLICY")) {
        auto policy = openocean::resource::PerformancePolicy::load(policy_path);
        if (!policy.ok()) throw std::invalid_argument(policy.status().message());
        config.performance = std::move(policy).value();
    }
    config.max_concurrent_runs = 4;
    config.event_ring_capacity = 4096;
    return config;
}

[[nodiscard]] openocean::Result<std::string> read_text_limited(const fs::path& path,
                                                               std::string field_path) {
    std::error_code ec;
    if (!fs::is_regular_file(path, ec) || ec) {
        return openocean::Result<std::string>::Error(host_status(
            openocean::ErrorCode::kFileNotFound, "file does not exist: " + path.string(),
            std::move(field_path), "Pass an existing regular file."));
    }
    return io::read_text_file_bounded(path, kMaxScenarioBytes);
}

[[nodiscard]] openocean::Status write_text(const fs::path& path, const std::string& text) {
    auto status = ensure_output_parent(path);
    if (!status.ok()) return status;
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    if (!file.is_open()) {
        return host_status(openocean::ErrorCode::kIoError,
                           "failed to open output file: " + path.string(), "out",
                           "Choose a writable output path.");
    }
    file << text;
    return openocean::Status::Ok();
}

}  // namespace openocean::app_host
