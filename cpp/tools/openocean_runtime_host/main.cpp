#include "openocean/api/runner.hpp"
#include "openocean/artifact/shared_artifact_store.hpp"
#include "openocean/base/status.hpp"
#include "openocean/diagnostics/severity.hpp"
#include "openocean/plugin/runtime_resolver.hpp"
#include "openocean/process/process_pool.hpp"
#include "openocean/process/protocol_worker_runtime.hpp"
#include "openocean/provenance/provenance_writer.hpp"
#include "openocean/report/html_report.hpp"
#include "openocean/resource/atomic_file_writer.hpp"
#include "openocean/version.hpp"

#include <nlohmann/json.hpp>

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <iostream>
#include <optional>
#include <string>
#include <system_error>
#include <utility>

namespace {

using Json = nlohmann::ordered_json;
namespace fs = std::filesystem;

constexpr std::size_t kSharedArtifactBudgetBytes = 512U * 1024U * 1024U;

void print_usage(std::ostream& out) {
    out << "Usage:\n"
        << "  openocean_runtime_host --help\n"
        << "  openocean_runtime_host probe --store <plugin-store>\n"
        << "  openocean_runtime_host run-sample --store <plugin-store> --plugin <plugin-id> "
           "[--plugin-version <version>] --snapshot <snapshot.json> [--report <report.html>] "
           "[--cache-root <dir>] [--run-id <id>] [--workflow-name <name>]\n";
}

struct ProbeOptions {
    fs::path store_root;
};

struct RunSampleOptions {
    fs::path store_root;
    std::string plugin_id;
    std::string plugin_version;
    fs::path snapshot_path;
    fs::path report_path;
    fs::path cache_root;
    std::string run_id;
    std::string workflow_name;
};

[[nodiscard]] openocean::Status host_status(openocean::ErrorCode code,
                                            std::string message,
                                            std::string field_path,
                                            std::string suggestion) {
    return openocean::Status::Error(code,
                                    std::move(message),
                                    "runtime_host",
                                    {},
                                    {},
                                    std::move(field_path),
                                    std::move(suggestion));
}

[[nodiscard]] Json status_json(const openocean::Status& status) {
    return Json{
        {"code", std::string(openocean::to_string(status.code()))},
        {"message", status.message()},
        {"field_path", status.field_path()},
        {"suggestion", status.suggestion()},
    };
}

[[nodiscard]] Json diagnostic_json(const openocean::diagnostics::Diagnostic& diagnostic) {
    return Json{
        {"severity", std::string(openocean::diagnostics::to_string(diagnostic.severity))},
        {"code", diagnostic.code},
        {"message", diagnostic.message},
        {"node_id", diagnostic.node_id},
        {"pin_id", diagnostic.pin_id},
        {"field_path", diagnostic.field_path},
        {"suggestion", diagnostic.suggestion},
    };
}

[[nodiscard]] Json runner_json(const openocean::api::RunnerResult& result) {
    Json diagnostics = Json::array();
    for (const auto& diagnostic : result.diagnostics) {
        diagnostics.push_back(diagnostic_json(diagnostic));
    }

    Json out;
    out["ok"] = result.ok();
    out["stage"] = std::string(openocean::api::to_string(result.stage));
    out["status"] = std::string(openocean::api::to_string(result.status));
    out["snapshot_path"] = result.snapshot_path.string();
    out["diagnostics"] = std::move(diagnostics);
    if (result.plan.has_value()) {
        out["plan"] = Json{
            {"id", result.plan->id},
            {"graph_id", result.plan->graph_id},
            {"node_count", result.plan->nodes.size()},
        };
    }
    out["execution"] = Json{
        {"all_succeeded", result.execution.all_succeeded},
        {"succeeded", result.execution.succeeded},
        {"failed", result.execution.failed},
        {"cancelled", result.execution.cancelled},
        {"paused", result.execution.paused},
        {"skipped_by_cache", result.execution.skipped_by_cache},
        {"skipped_by_resume", result.execution.skipped_by_resume},
    };
    if (result.snapshot_status.is_error()) {
        out["snapshot_status"] = status_json(result.snapshot_status);
    }
    return out;
}

int emit_failure(const openocean::Status& status,
                 int exit_code,
                 const RunSampleOptions* options = nullptr) {
    Json out;
    out["ok"] = false;
    out["status"] = status_json(status);
    if (options != nullptr) {
        out["plugin_id"] = options->plugin_id;
        out["plugin_version"] = options->plugin_version;
        out["snapshot_path"] = options->snapshot_path.string();
        out["report_path"] = options->report_path.string();
    }
    std::cout << out.dump() << "\n";
    return exit_code;
}

bool parse_probe_args(int argc,
                      const char* const* argv,
                      ProbeOptions& options,
                      std::string& error) {
    if (argc < 4) {
        error = "probe requires --store <plugin-store>";
        return false;
    }
    for (int i = 2; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--store") {
            if (i + 1 >= argc) {
                error = "--store requires a value";
                return false;
            }
            options.store_root = argv[++i];
            continue;
        }
        error = "unknown argument: " + arg;
        return false;
    }
    if (options.store_root.empty()) {
        error = "plugin store path must not be empty";
        return false;
    }
    return true;
}

bool parse_run_sample_args(int argc,
                           const char* const* argv,
                           RunSampleOptions& options,
                           std::string& error) {
    if (argc < 8) {
        error = "run-sample requires --store, --plugin and --snapshot";
        return false;
    }
    for (int i = 2; i < argc; ++i) {
        const std::string arg = argv[i];
        auto require_value = [&](const char* field) -> std::optional<std::string> {
            if (i + 1 >= argc) {
                error = std::string(field) + " requires a value";
                return std::nullopt;
            }
            return std::string(argv[++i]);
        };

        if (arg == "--store") {
            auto value = require_value("--store");
            if (!value.has_value()) return false;
            options.store_root = *value;
        } else if (arg == "--plugin") {
            auto value = require_value("--plugin");
            if (!value.has_value()) return false;
            options.plugin_id = *value;
        } else if (arg == "--plugin-version") {
            auto value = require_value("--plugin-version");
            if (!value.has_value()) return false;
            options.plugin_version = *value;
        } else if (arg == "--snapshot") {
            auto value = require_value("--snapshot");
            if (!value.has_value()) return false;
            options.snapshot_path = *value;
        } else if (arg == "--report") {
            auto value = require_value("--report");
            if (!value.has_value()) return false;
            options.report_path = *value;
        } else if (arg == "--cache-root") {
            auto value = require_value("--cache-root");
            if (!value.has_value()) return false;
            options.cache_root = *value;
        } else if (arg == "--run-id") {
            auto value = require_value("--run-id");
            if (!value.has_value()) return false;
            options.run_id = *value;
        } else if (arg == "--workflow-name") {
            auto value = require_value("--workflow-name");
            if (!value.has_value()) return false;
            options.workflow_name = *value;
        } else {
            error = "unknown argument: " + arg;
            return false;
        }
    }
    if (options.store_root.empty()) {
        error = "plugin store path must not be empty";
        return false;
    }
    if (options.plugin_id.empty()) {
        error = "plugin id must not be empty";
        return false;
    }
    if (options.snapshot_path.empty()) {
        error = "snapshot path must not be empty";
        return false;
    }
    return true;
}

[[nodiscard]] openocean::Status ensure_output_parent(const fs::path& path,
                                                     std::string field_path) {
    const auto parent = path.parent_path();
    if (parent.empty()) return openocean::Status::Ok();
    std::error_code ec;
    if (fs::exists(parent, ec)) {
        if (!fs::is_directory(parent, ec) || ec) {
            return host_status(openocean::ErrorCode::kInvalidArgument,
                               "output parent is not a directory: " + parent.string(),
                               std::move(field_path),
                               "Choose an output path whose parent is a directory.");
        }
        return openocean::Status::Ok();
    }
    fs::create_directories(parent, ec);
    if (ec) {
        return host_status(openocean::ErrorCode::kIoError,
                           "failed to create output parent: " + parent.string(),
                           std::move(field_path),
                           "Choose a writable output directory.");
    }
    return openocean::Status::Ok();
}

[[nodiscard]] openocean::Status write_text_atomic(const fs::path& path,
                                                  const std::string& text,
                                                  std::string field_path) {
    auto parent = ensure_output_parent(path, field_path);
    if (!parent.ok()) return parent;

    openocean::resource::AtomicFileWriter writer(path.string());
    auto status = writer.open();
    if (!status.ok()) return status;
    status = writer.write(text.data(), text.size());
    if (!status.ok()) return status;
    return writer.commit();
}

[[nodiscard]] openocean::process::ProcessPoolPolicy runtime_host_pool_policy() {
    openocean::process::ProcessPoolPolicy policy;
    policy.max_workers = 1;
    policy.lease_timeout = std::chrono::milliseconds{5000};
    policy.idle_ttl = std::chrono::milliseconds{1000};
    policy.max_requests_per_worker = 1;
    policy.reset_after_run = false;
    return policy;
}

int probe_store(const ProbeOptions& options) {
    auto entries = openocean::plugin::list_installed_plugins(options.store_root);
    if (entries.is_error()) {
        std::cerr << entries.status().message() << "\n";
        return 2;
    }

    Json out;
    out["runtime"] = "openocean_runtime_host";
    out["version"] = openocean::library_version().to_string();
    out["store_root"] = options.store_root.string();
    out["package_count"] = entries.value().size();
    out["packages"] = Json::array();
    for (const auto& entry : entries.value()) {
        out["packages"].push_back(Json{
            {"plugin_id", entry.plugin_id},
            {"plugin_version", entry.plugin_version},
            {"abi_version", entry.abi_version},
            {"package_digest", entry.package_digest},
            {"install_root", entry.install_root.string()},
        });
    }
    std::cout << out.dump() << "\n";
    return 0;
}

int run_sample(const RunSampleOptions& options) {
    const auto snapshot_parent = options.snapshot_path.parent_path().empty()
        ? fs::current_path()
        : options.snapshot_path.parent_path();
    auto parent_status = ensure_output_parent(options.snapshot_path, "snapshot");
    if (!parent_status.ok()) return emit_failure(parent_status, 2, &options);
    if (!options.report_path.empty()) {
        parent_status = ensure_output_parent(options.report_path, "report");
        if (!parent_status.ok()) return emit_failure(parent_status, 2, &options);
    }

    openocean::artifact::SharedArtifactBudget budget;
    budget.max_total_bytes = kSharedArtifactBudgetBytes;
    budget.max_run_bytes = kSharedArtifactBudgetBytes;
    budget.max_node_bytes = kSharedArtifactBudgetBytes;
    openocean::artifact::SharedArtifactStore artifact_store(budget, 1);
    openocean::process::ProcessPoolManager pool(runtime_host_pool_policy());

    openocean::plugin::RuntimeResolveOptions resolve_options;
    resolve_options.plugin_store_root = options.store_root;
    resolve_options.plugin_id = options.plugin_id;
    resolve_options.plugin_version = options.plugin_version;
    resolve_options.process_root = snapshot_parent / ".openocean_runtime_host_process_pool";
    resolve_options.shared_artifacts = &artifact_store;
    auto resolved = openocean::plugin::resolve_process_worker_runtime(resolve_options);
    if (resolved.is_error()) return emit_failure(resolved.status(), 2, &options);

    auto graph = openocean::plugin::load_installed_sample_graph(options.store_root,
                                                               options.plugin_id,
                                                               options.plugin_version);
    if (graph.is_error()) return emit_failure(graph.status(), 2, &options);

    auto patch = openocean::plugin::patch_graph_node_for_runtime(graph.value(),
                                                                 resolved.value().package.manifest,
                                                                 resolved.value().spec);
    if (!patch.ok()) return emit_failure(patch, 2, &options);

    auto payload = openocean::plugin::load_installed_sample_payload(options.store_root,
                                                                   options.plugin_id,
                                                                   options.plugin_version);
    if (payload.is_error()) return emit_failure(payload.status(), 2, &options);

    openocean::runtime::NodeExecutorRegistry executors;
    openocean::process::ProtocolWorkerRuntimeOptions runtime_options;
    runtime_options.pool_manager = &pool;
    runtime_options.require_cache_identity = true;
    runtime_options.default_manifest_node_id = resolved.value().spec.pool_key.manifest_node_id;
    runtime_options.specs_by_manifest_node_id.emplace(
        resolved.value().spec.pool_key.manifest_node_id,
        resolved.value().spec);
    runtime_options.specs_by_node_id.emplace("sample_node", resolved.value().spec);
    runtime_options.default_inputs_by_node_id.emplace("sample_node", payload.value());

    auto install_status = openocean::process::install_protocol_worker_node_executor(
        executors,
        std::move(runtime_options));
    if (!install_status.ok()) return emit_failure(install_status, 2, &options);

    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    openocean::api::RunnerRequest request;
    request.graph = std::move(graph).value();
    request.compile_options =
        openocean::plugin::relaxed_runtime_compile_options("runtime-host-sample");
    request.run_id = options.run_id.empty()
        ? "oob-bellhop-sample-" + std::to_string(stamp)
        : options.run_id;
    request.workflow_name = options.workflow_name.empty()
        ? "OOB Bellhop SDK E2E sample"
        : options.workflow_name;
    request.cache_root = options.cache_root.empty()
        ? snapshot_parent / ".openocean_runtime_host_cache"
        : options.cache_root;
    request.snapshot_path = options.snapshot_path;
    request.node_executors = &executors;

    openocean::api::Runner runner;
    auto result = runner.run(request);

    Json out = runner_json(result);
    out["plugin_id"] = resolved.value().entry.plugin_id;
    out["plugin_version"] = resolved.value().entry.plugin_version;
    out["abi_version"] = resolved.value().entry.abi_version;
    out["package_digest"] = resolved.value().entry.package_digest;
    out["run_id"] = request.run_id;
    out["snapshot_path"] = options.snapshot_path.string();
    out["report_path"] = options.report_path.string();

    if (result.ok() && !options.report_path.empty()) {
        openocean::provenance::ProvenanceWriter writer;
        auto snapshot = writer.read_json(options.snapshot_path);
        if (snapshot.is_error()) {
            out["ok"] = false;
            out["report_status"] = status_json(snapshot.status());
            std::cout << out.dump() << "\n";
            pool.shutdown();
            artifact_store.shutdown();
            return 2;
        }
        openocean::report::HtmlReportBuilder builder;
        auto status = write_text_atomic(options.report_path,
                                        builder.render(snapshot.value()),
                                        "report");
        if (!status.ok()) {
            out["ok"] = false;
            out["report_status"] = status_json(status);
            std::cout << out.dump() << "\n";
            pool.shutdown();
            artifact_store.shutdown();
            return 2;
        }
    }

    std::cout << out.dump() << "\n";
    pool.shutdown();
    artifact_store.shutdown();
    return result.ok() ? 0 : 2;
}

}  // namespace

int main(int argc, const char* const* argv) {
    if (argc < 2) {
        print_usage(std::cerr);
        return 1;
    }

    const std::string command = argv[1];
    if (command == "--help" || command == "-h") {
        print_usage(std::cout);
        return 0;
    }

    if (command == "probe") {
        ProbeOptions options;
        std::string error;
        if (!parse_probe_args(argc, argv, options, error)) {
            std::cerr << error << "\n";
            print_usage(std::cerr);
            return 1;
        }
        return probe_store(options);
    }

    if (command == "run-sample") {
        RunSampleOptions options;
        std::string error;
        if (!parse_run_sample_args(argc, argv, options, error)) {
            std::cerr << error << "\n";
            print_usage(std::cerr);
            return 1;
        }
        return run_sample(options);
    }

    std::cerr << "unknown command: " << command << "\n";
    print_usage(std::cerr);
    return 1;
}
