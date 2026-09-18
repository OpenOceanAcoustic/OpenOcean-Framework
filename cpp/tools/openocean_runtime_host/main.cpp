#include <chrono>
#include <cstdint>
#include <filesystem>
#include <iostream>
#include <nlohmann/json.hpp>
#include <optional>
#include <string>
#include <system_error>
#include <utility>

#include "openocean/app/openocean_engine.hpp"
#include "openocean/base/status.hpp"
#include "openocean/diagnostics/severity.hpp"
#include "openocean/plugin/runtime_resolver.hpp"
#include "openocean/version.hpp"

namespace {

using Json = nlohmann::ordered_json;
namespace fs = std::filesystem;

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

[[nodiscard]] openocean::Status host_status(openocean::ErrorCode code, std::string message,
                                            std::string field_path, std::string suggestion) {
    return openocean::Status::Error(code, std::move(message), "runtime_host", {}, {},
                                    std::move(field_path), std::move(suggestion));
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

[[nodiscard]] Json run_status_json(const openocean::app::EngineRunStatus& result) {
    Json diagnostics = Json::array();
    for (const auto& diagnostic : result.diagnostics) {
        diagnostics.push_back(diagnostic_json(diagnostic));
    }

    Json out;
    out["ok"] = result.ok();
    out["stage"] = std::string(openocean::api::to_string(result.stage));
    out["status"] = std::string(openocean::api::to_string(result.status));
    out["snapshot_path"] = result.snapshot_path.string();
    out["stage_timings_us"] = result.stage_timings_us;
    out["compile_cache_hit"] = result.compile_cache_hit;
    out["diagnostics"] = std::move(diagnostics);
    out["execution"] = Json{
        {"all_succeeded", result.execution.all_succeeded},
        {"succeeded", result.execution.succeeded},
        {"failed", result.execution.failed},
        {"cancelled", result.execution.cancelled},
        {"paused", result.execution.paused},
        {"skipped_by_cache", result.execution.skipped_by_cache},
        {"skipped_by_resume", result.execution.skipped_by_resume},
    };
    return out;
}

int emit_failure(const openocean::Status& status, int exit_code,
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

bool parse_probe_args(int argc, const char* const* argv, ProbeOptions& options,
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

bool parse_run_sample_args(int argc, const char* const* argv, RunSampleOptions& options,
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

[[nodiscard]] openocean::Status ensure_output_parent(const fs::path& path, std::string field_path) {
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
                           std::move(field_path), "Choose a writable output directory.");
    }
    return openocean::Status::Ok();
}

int probe_store(const ProbeOptions& options) {
    auto entries = openocean::plugin::list_installed_plugins(options.store_root);
    if (entries.is_error()) {
        std::cerr << entries.status().message();
        if (!entries.status().field_path().empty()) {
            std::cerr << ": " << entries.status().field_path();
        } else {
            std::cerr << ": " << (options.store_root / "registry.json").string();
        }
        std::cerr << "\n";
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

    openocean::app::EngineConfig config;
    config.workspace_root = snapshot_parent;
    config.plugin_store_root = options.store_root;
    config.cache_root = options.cache_root.empty()
                            ? snapshot_parent / ".openocean_runtime_host_cache"
                            : options.cache_root;
    config.snapshot_root = snapshot_parent;
    config.report_root = options.report_path.empty() || options.report_path.parent_path().empty()
                             ? snapshot_parent
                             : options.report_path.parent_path();
    config.process_pool_root = snapshot_parent / ".openocean_runtime_host_process_pool";
    openocean::app::OpenOceanEngine engine(std::move(config));

    auto resolved = engine.resolve_plugin_runtime(options.plugin_id, options.plugin_version);
    if (resolved.is_error()) return emit_failure(resolved.status(), 2, &options);

    auto sample = engine.load_installed_sample(options.plugin_id, options.plugin_version);
    if (sample.is_error()) return emit_failure(sample.status(), 2, &options);

    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    const auto session_id = "runtime-host-sample-" + std::to_string(stamp);
    auto session = engine.create_session(session_id);
    if (session.is_error()) return emit_failure(session.status(), 2, &options);
    auto set_document =
        engine.set_blueprint_document_json(session_id, sample.value().blueprint_document_json);
    if (!set_document.ok()) return emit_failure(set_document, 2, &options);

    openocean::app::RunOptions run_options;
    run_options.run_id =
        options.run_id.empty() ? "oob-plugin-sample-" + std::to_string(stamp) : options.run_id;
    run_options.workflow_name =
        options.workflow_name.empty() ? "OOB plugin SDK E2E sample" : options.workflow_name;
    run_options.cache_root = options.cache_root;
    run_options.snapshot_path = options.snapshot_path;
    run_options.report_path = options.report_path;
    run_options.write_report = !options.report_path.empty();
    auto result = engine.run_blocking(session_id, std::move(run_options));
    if (result.is_error()) return emit_failure(result.status(), 2, &options);

    Json out = run_status_json(result.value());
    out["plugin_id"] = resolved.value().entry.plugin_id;
    out["plugin_version"] = resolved.value().entry.plugin_version;
    out["abi_version"] = resolved.value().entry.abi_version;
    out["package_digest"] = resolved.value().entry.package_digest;
    out["run_id"] = result.value().run_id;
    out["snapshot_path"] = options.snapshot_path.string();
    out["report_path"] = options.report_path.string();

    std::cout << out.dump() << "\n";
    return result.value().ok() ? 0 : 2;
}

}  // namespace

int main(int argc, const char* const* argv) try {
    if (argc < 2) {
        print_usage(std::cerr);
        return 1;
    }

    const std::string command = argv[1];
    if (command == "--version") {
        std::cout << openocean::product_version_banner("openocean_runtime_host") << '\n';
        return 0;
    }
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
} catch (const std::exception& error) {
    std::cerr << "OpenOcean command failed: " << error.what() << '\n';
    return 1;
} catch (...) {
    std::cerr << "OpenOcean command failed with an unknown exception\n";
    return 1;
}
