#include "snapshot.hpp"

#include <cstddef>
#include <filesystem>
#include <nlohmann/json.hpp>
#include <string>
#include <system_error>
#include <utility>

#include "diagnostics.hpp"
#include "openocean/debug/debug_controller.hpp"
#include "openocean/provenance/provenance_writer.hpp"
#include "openocean/report/html_report.hpp"
#include "openocean/resource/atomic_file_writer.hpp"
#include "openocean/resource/failure_artifact_materializer.hpp"
#include "openocean/resource/resource_ledger.hpp"

namespace openocean::app::engine {
namespace fs = std::filesystem;
using Json = nlohmann::ordered_json;
[[nodiscard]] Status ensure_directory(const fs::path& path, std::string field_path) {
    if (path.empty()) {
        return app_status(ErrorCode::kInvalidArgument, "directory path is empty",
                          std::move(field_path), "Configure a writable directory.");
    }
    std::error_code ec;
    if (fs::exists(path, ec)) {
        if (!fs::is_directory(path, ec) || ec) {
            return app_status(ErrorCode::kInvalidArgument,
                              "path is not a directory: " + path.string(), std::move(field_path),
                              "Choose a directory path.");
        }
        return Status::Ok();
    }
    fs::create_directories(path, ec);
    if (ec) {
        return app_status(ErrorCode::kIoError, "failed to create directory: " + path.string(),
                          std::move(field_path), "Choose a writable directory.");
    }
    return Status::Ok();
}

[[nodiscard]] Status ensure_parent(const fs::path& path, std::string field_path) {
    const auto parent = path.parent_path();
    if (parent.empty()) return Status::Ok();
    return ensure_directory(parent, std::move(field_path));
}

[[nodiscard]] Status write_text_atomic(const fs::path& path, const std::string& text,
                                       std::string field_path) {
    auto status = ensure_parent(path, std::move(field_path));
    if (!status.ok()) return status;

    resource::AtomicFileWriter writer(path.string());
    status = writer.open();
    if (!status.ok()) return status;
    status = writer.write(text.data(), text.size());
    if (!status.ok()) return status;
    return writer.commit();
}

[[nodiscard]] Status write_report_from_snapshot(const fs::path& snapshot_path,
                                                const fs::path& report_path) {
    if (snapshot_path.empty() || report_path.empty()) {
        return app_status(ErrorCode::kInvalidArgument, "snapshot and report paths are required",
                          "report", "Provide both snapshot_path and report_path.");
    }
    provenance::ProvenanceWriter writer;
    auto snapshot = writer.read_json(snapshot_path);
    if (snapshot.is_error()) return snapshot.status();

    report::HtmlReportBuilder builder;
    return write_text_atomic(report_path, builder.render(snapshot.value()), "report_path");
}

[[nodiscard]] Status append_resource_facts(const fs::path& snapshot_path,
                                           const resource::ResourceLedgerSummary& resources) {
    if (snapshot_path.empty()) return Status::Ok();
    provenance::ProvenanceWriter writer;
    auto snapshot = writer.read_json(snapshot_path);
    if (snapshot.is_error()) return snapshot.status();
    const auto& current = resources.current.observation;
    snapshot.value().attributes["resource.final.quiescent"] =
        current.quiescent() ? "true" : "false";
    snapshot.value().attributes["resource.final.active_runs"] = std::to_string(current.active_runs);
    snapshot.value().attributes["resource.final.active_thread_tasks"] =
        std::to_string(current.active_thread_tasks);
    snapshot.value().attributes["resource.final.active_worker_leases"] =
        std::to_string(current.active_worker_leases);
    snapshot.value().attributes["resource.final.shared_allocations"] =
        std::to_string(current.shared_allocations);
    snapshot.value().attributes["resource.final.shared_bytes"] =
        std::to_string(current.shared_bytes);
    snapshot.value().attributes["resource.final.managed_temp_directories"] =
        std::to_string(current.managed_temp_directories);
    snapshot.value().attributes["resource.peak.active_runs"] =
        std::to_string(resources.peak.active_runs);
    snapshot.value().attributes["resource.peak.active_thread_tasks"] =
        std::to_string(resources.peak.active_thread_tasks);
    snapshot.value().attributes["resource.peak.active_worker_leases"] =
        std::to_string(resources.peak.active_worker_leases);
    snapshot.value().attributes["resource.peak.shared_bytes"] =
        std::to_string(resources.peak.shared_bytes);
    return writer.write_json(snapshot.value(), snapshot_path);
}

[[nodiscard]] Status append_stage_timing_facts(
    const fs::path& snapshot_path,
    const std::map<std::string, std::uint64_t>& stage_timings_us,
    bool compile_cache_hit) {
    if (snapshot_path.empty()) return Status::Ok();
    provenance::ProvenanceWriter writer;
    auto snapshot = writer.read_json(snapshot_path);
    if (!snapshot.ok()) return snapshot.status();
    for (const auto& [stage, duration] : stage_timings_us)
        snapshot.value().attributes["timing." + stage + ".us"] = std::to_string(duration);
    snapshot.value().attributes["compile.cache_hit"] = compile_cache_hit ? "true" : "false";
    return writer.write_json(snapshot.value(), snapshot_path);
}

[[nodiscard]] Status append_debug_facts(const fs::path& snapshot_path,
                                        const debug::DebugController& controller) {
    if (snapshot_path.empty()) return Status::Ok();
    provenance::ProvenanceWriter writer;
    auto snapshot = writer.read_json(snapshot_path);
    if (!snapshot.ok()) return snapshot.status();
    const auto status = controller.status();
    snapshot.value().attributes["debug.session_id"] = status.debug_session_id;
    snapshot.value().attributes["debug.state"] = std::string(debug::to_string(status.state));
    snapshot.value().attributes["debug.pause_reason"] =
        std::string(debug::to_string(status.pause_reason));
    snapshot.value().attributes["debug.step_mode"] =
        std::string(debug::to_string(status.step_mode));
    snapshot.value().attributes["debug.breakpoint_id"] = status.breakpoint_id;
    snapshot.value().attributes["debug.breakpoint_hit_count"] =
        std::to_string(status.breakpoint_hit_count);
    snapshot.value().attributes["debug.command_sequence"] = std::to_string(status.command_sequence);
    snapshot.value().attributes["debug.boundary.kind"] =
        std::string(debug::to_string(status.boundary.kind));
    snapshot.value().attributes["debug.boundary.asset_id"] = status.boundary.asset_id;
    snapshot.value().attributes["debug.boundary.call_site_path"] = status.boundary.call_site_path;
    snapshot.value().attributes["debug.boundary.node_id"] = status.boundary.node_id;
    snapshot.value().attributes["debug.boundary.interface_asset_id"] =
        status.boundary.interface_asset_id;
    snapshot.value().attributes["debug.boundary.method_id"] = status.boundary.method_id;
    const auto call_stack = controller.call_stack();
    snapshot.value().attributes["debug.call_stack_count"] = std::to_string(call_stack.size());
    for (std::size_t index = 0; index < call_stack.size(); ++index) {
        const auto prefix = "debug.call_stack." + std::to_string(index) + ".";
        snapshot.value().attributes[prefix + "frame_id"] = call_stack[index].frame_id;
        snapshot.value().attributes[prefix + "asset_id"] = call_stack[index].asset_id;
        snapshot.value().attributes[prefix + "asset_digest"] = call_stack[index].asset_digest;
        snapshot.value().attributes[prefix + "call_site_path"] = call_stack[index].call_site_path;
        snapshot.value().attributes[prefix + "current_node_id"] = call_stack[index].current_node_id;
    }
    const auto watches = controller.watch_values();
    snapshot.value().attributes["debug.watch_count"] = std::to_string(watches.size());
    for (std::size_t index = 0; index < watches.size(); ++index) {
        const auto prefix = "debug.watch." + std::to_string(index) + ".";
        snapshot.value().attributes[prefix + "id"] = watches[index].watch_id;
        snapshot.value().attributes[prefix + "digest"] = watches[index].digest;
        snapshot.value().attributes[prefix + "bytes"] = std::to_string(watches[index].bytes);
        snapshot.value().attributes[prefix + "truncated"] =
            watches[index].truncated ? "true" : "false";
    }
    return writer.write_json(snapshot.value(), snapshot_path);
}

[[nodiscard]] Status append_failure_artifact_facts(const fs::path& snapshot_path,
                                                   const resource::FailureArtifactReport& report) {
    provenance::ProvenanceWriter writer;
    auto snapshot = writer.read_json(snapshot_path);
    if (snapshot.is_error()) return snapshot.status();
    snapshot.value().attributes["failure_artifacts.root"] = report.artifact_root.generic_string();
    snapshot.value().attributes["failure_artifacts.manifest"] =
        report.manifest_path.generic_string();
    snapshot.value().attributes["failure_artifacts.copied_files"] =
        std::to_string(report.copied_files);
    snapshot.value().attributes["failure_artifacts.skipped_files"] =
        std::to_string(report.skipped_files);
    snapshot.value().attributes["failure_artifacts.error_files"] =
        std::to_string(report.error_files);
    snapshot.value().attributes["failure_artifacts.copied_bytes"] =
        std::to_string(report.copied_bytes);
    return writer.write_json(snapshot.value(), snapshot_path);
}
}  // namespace openocean::app::engine
