#include "openocean/api/runner.hpp"
#include "openocean/artifact/shared_artifact_store.hpp"
#include "openocean/base/status.hpp"
#include "openocean/blueprint/graph.hpp"
#include "openocean/diagnostics/severity.hpp"
#include "openocean/plugin/sdk.hpp"
#include "openocean/process/process_pool.hpp"
#include "openocean/process/protocol_worker_runtime.hpp"
#include "openocean/provenance/provenance_writer.hpp"
#include "openocean/report/html_report.hpp"
#include "openocean/resource/atomic_file_writer.hpp"
#include "openocean/version.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace {

using Json = nlohmann::ordered_json;
namespace fs = std::filesystem;

constexpr std::uintmax_t kMaxRuntimeHostJsonBytes = 32ULL * 1024ULL * 1024ULL;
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

struct RegistryEntry {
    std::string plugin_id;
    std::string plugin_version;
    std::string abi_version;
    std::string package_digest;
    fs::path install_root;
    std::uint64_t generation = 1;
    Json raw = Json::object();
};

struct PackageRuntimeFacts {
    std::string stable_abi_version;
    std::string payload_encoding;
    std::string interface_hash;
    std::string interface_schema_id;
    std::string interface_schema_version;
    std::map<std::string, std::string> snapshot_attributes;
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

[[nodiscard]] openocean::Result<std::string> read_file_limited(
    const fs::path& path,
    std::uintmax_t max_bytes,
    std::string field_path) {
    std::error_code ec;
    if (!fs::exists(path, ec) || ec) {
        return openocean::Result<std::string>::Error(host_status(
            openocean::ErrorCode::kFileNotFound,
            "file does not exist: " + path.string(),
            std::move(field_path),
            "Pass an existing file path."));
    }
    if (!fs::is_regular_file(path, ec) || ec) {
        return openocean::Result<std::string>::Error(host_status(
            openocean::ErrorCode::kInvalidArgument,
            "path is not a regular file: " + path.string(),
            std::move(field_path),
            "Pass a regular file path."));
    }
    const auto size = fs::file_size(path, ec);
    if (ec || size > max_bytes) {
        return openocean::Result<std::string>::Error(host_status(
            openocean::ErrorCode::kResourceExhausted,
            "file is too large to read: " + path.string(),
            std::move(field_path),
            "Keep runtime host JSON artifacts under the supported size limit."));
    }
    std::ifstream file(path, std::ios::binary);
    if (!file.is_open()) {
        return openocean::Result<std::string>::Error(host_status(
            openocean::ErrorCode::kIoError,
            "failed to open file: " + path.string(),
            std::move(field_path),
            "Check file permissions."));
    }
    std::ostringstream buffer;
    buffer << file.rdbuf();
    return openocean::Result<std::string>::Ok(buffer.str());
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

[[nodiscard]] openocean::Result<Json> read_registry(const fs::path& store_root) {
    const auto registry_path = store_root / "registry.json";
    auto text = read_file_limited(registry_path,
                                  kMaxRuntimeHostJsonBytes,
                                  "registry.json");
    if (text.is_error()) return openocean::Result<Json>::Error(text.status());

    const auto registry = Json::parse(text.value(), nullptr, false);
    if (!registry.is_object() ||
        registry.value("format", std::string{}) != "openocean.plugin_store.v1" ||
        !registry.contains("packages") ||
        !registry["packages"].is_array()) {
        return openocean::Result<Json>::Error(host_status(
            openocean::ErrorCode::kJsonSyntax,
            "plugin store registry is invalid",
            "registry.json",
            "Install an .apkg with openocean_plugin_installer before probing or running."));
    }
    return openocean::Result<Json>::Ok(registry);
}

[[nodiscard]] openocean::Result<RegistryEntry> find_registry_entry(
    const fs::path& store_root,
    const std::string& plugin_id,
    const std::string& plugin_version) {
    auto registry = read_registry(store_root);
    if (registry.is_error()) {
        return openocean::Result<RegistryEntry>::Error(registry.status());
    }

    for (const auto& entry : registry.value()["packages"]) {
        if (!entry.is_object()) continue;
        if (entry.value("plugin_id", std::string{}) != plugin_id) continue;
        if (!plugin_version.empty() &&
            entry.value("plugin_version", std::string{}) != plugin_version) {
            continue;
        }

        RegistryEntry out;
        out.plugin_id = entry.value("plugin_id", std::string{});
        out.plugin_version = entry.value("plugin_version", std::string{});
        out.abi_version = entry.value("abi_version", std::string{});
        out.package_digest = entry.value("package_digest", std::string{});
        out.install_root = entry.value("install_root", std::string{});
        if (out.install_root.is_relative()) out.install_root = store_root / out.install_root;
        out.generation = entry.value("generation", std::uint64_t{1});
        out.raw = entry;
        return openocean::Result<RegistryEntry>::Ok(std::move(out));
    }

    return openocean::Result<RegistryEntry>::Error(host_status(
        openocean::ErrorCode::kPluginNotFound,
        plugin_version.empty()
            ? "plugin is not installed: " + plugin_id
            : "plugin is not installed: " + plugin_id + "@" + plugin_version,
        "registry.json.packages",
        "Build and install the plugin .apkg before running its sample."));
}

[[nodiscard]] bool path_inside_root(const fs::path& candidate, const fs::path& root) {
    std::error_code ec;
    const auto abs_candidate = fs::weakly_canonical(candidate, ec).lexically_normal();
    const auto abs_root = fs::weakly_canonical(root, ec).lexically_normal();
    auto candidate_it = abs_candidate.begin();
    auto root_it = abs_root.begin();
    for (; root_it != abs_root.end(); ++root_it, ++candidate_it) {
        if (candidate_it == abs_candidate.end() || *candidate_it != *root_it) {
            return false;
        }
    }
    return true;
}

[[nodiscard]] openocean::Result<Json> find_process_stub_json(
    const openocean::plugin::ApkgPackage& package) {
    for (const auto& file : package.files) {
        const auto rel = file.relative_path.generic_string();
        if (!rel.starts_with("stubs/process/") || file.relative_path.extension() != ".json") {
            continue;
        }
        const auto parsed = Json::parse(file.content, nullptr, false);
        if (parsed.is_object() &&
            parsed.value("target", std::string{}) == "process_worker") {
            return openocean::Result<Json>::Ok(parsed);
        }
    }
    return openocean::Result<Json>::Error(host_status(
        openocean::ErrorCode::kFieldMissing,
        "installed package has no process worker stub",
        "stubs/process",
        "Build the plugin package with process_worker executor metadata."));
}

[[nodiscard]] std::string digest_for_runtime_executable(
    const openocean::plugin::ApkgPackage& package,
    const fs::path& executable) {
    const auto filename = executable.filename();
    for (const auto& [rel, digest] : package.file_digests) {
        const fs::path rel_path = rel;
        if (rel_path.filename() == filename &&
            rel_path.generic_string().starts_with("runtime/")) {
            return digest;
        }
    }
    return package.package_digest;
}

[[nodiscard]] openocean::Result<fs::path> resolve_installed_executable(
    const fs::path& install_root,
    const Json& stub) {
    const fs::path declared = stub.value("executable", std::string{});
    if (declared.empty()) {
        return openocean::Result<fs::path>::Error(host_status(
            openocean::ErrorCode::kFieldMissing,
            "process worker stub is missing executable",
            "stubs/process[].executable",
            "Regenerate the package with an executable process worker stub."));
    }

    fs::path candidate = install_root / "runtime" / declared.filename();
    std::error_code ec;
    if (!fs::is_regular_file(candidate, ec) || ec) {
        candidate = declared.is_relative() ? install_root / declared : declared;
    }
    if (!fs::is_regular_file(candidate, ec) || ec) {
        return openocean::Result<fs::path>::Error(host_status(
            openocean::ErrorCode::kFileNotFound,
            "installed process worker executable does not exist",
            "runtime.executable",
            "Rebuild and reinstall the package so runtime/<worker> is present."));
    }
    if (!path_inside_root(candidate, install_root)) {
        return openocean::Result<fs::path>::Error(host_status(
            openocean::ErrorCode::kInvalidArgument,
            "process worker executable is outside the installed package root",
            "runtime.executable",
            "Use a package-owned runtime executable, not an arbitrary external path."));
    }
    return openocean::Result<fs::path>::Ok(std::move(candidate));
}

[[nodiscard]] PackageRuntimeFacts package_runtime_facts(
    const openocean::plugin::ApkgPackage& package,
    const RegistryEntry& entry) {
    PackageRuntimeFacts facts;
    facts.snapshot_attributes["package.digest"] = entry.package_digest.empty()
        ? package.package_digest
        : entry.package_digest;

    const auto file_it = std::find_if(package.files.begin(),
                                      package.files.end(),
                                      [](const auto& file) {
                                          return file.relative_path == "package.json";
                                      });
    if (file_it == package.files.end()) return facts;

    const auto metadata = Json::parse(file_it->content, nullptr, false);
    if (!metadata.is_object()) return facts;

    facts.stable_abi_version = metadata.value("stable_abi_version", std::string{});
    facts.payload_encoding = metadata.value("payload_encoding", std::string{});
    facts.snapshot_attributes["package.stable_abi_version"] = facts.stable_abi_version;
    facts.snapshot_attributes["package.payload_encoding"] = facts.payload_encoding;

    if (metadata.contains("interfaces") && metadata["interfaces"].is_array() &&
        !metadata["interfaces"].empty() && metadata["interfaces"][0].is_object()) {
        const auto& iface = metadata["interfaces"][0];
        facts.interface_schema_id = iface.value("schema_id", std::string{});
        facts.interface_schema_version = iface.value("schema_version", std::string{});
        facts.interface_hash = iface.value("interface_hash", std::string{});
        facts.snapshot_attributes["stable_abi.version"] = facts.stable_abi_version;
        facts.snapshot_attributes["stable_abi.encoding"] = facts.payload_encoding;
        facts.snapshot_attributes["stable_abi.schema_id"] = facts.interface_schema_id;
        facts.snapshot_attributes["stable_abi.schema_version"] = facts.interface_schema_version;
        facts.snapshot_attributes["stable_abi.interface_hash"] = facts.interface_hash;
    }
    return facts;
}

[[nodiscard]] openocean::Result<openocean::process::ProtocolWorkerRuntimeSpec>
build_protocol_runtime_spec(const openocean::plugin::ApkgPackage& package,
                            const RegistryEntry& entry,
                            const Json& stub,
                            const fs::path& process_root,
                            openocean::artifact::SharedArtifactStore& artifact_store) {
    auto executable = resolve_installed_executable(entry.install_root, stub);
    if (executable.is_error()) {
        return openocean::Result<openocean::process::ProtocolWorkerRuntimeSpec>::Error(
            executable.status());
    }

    const auto node_json = stub.value("node", Json::object());
    const auto manifest_node_id = node_json.is_object()
        ? node_json.value("id", std::string{})
        : std::string{};
    if (manifest_node_id.empty()) {
        return openocean::Result<openocean::process::ProtocolWorkerRuntimeSpec>::Error(
            host_status(openocean::ErrorCode::kFieldMissing,
                        "process worker stub node id is missing",
                        "stubs/process[].node.id",
                        "Regenerate the package with SDK node metadata."));
    }

    const auto protocol = stub.value("protocol", std::string{});
    const auto cache_identity = stub.value("cache_identity_hint", std::string{});
    if (protocol.empty() || cache_identity.empty()) {
        return openocean::Result<openocean::process::ProtocolWorkerRuntimeSpec>::Error(
            host_status(openocean::ErrorCode::kFieldMissing,
                        "process worker stub is missing protocol or cache identity",
                        "stubs/process[]",
                        "Regenerate the package with SDK process worker metadata."));
    }

    const auto executable_digest = digest_for_runtime_executable(package, executable.value());
    const std::string environment_fingerprint = "env:none";

    openocean::process::ProcessPoolKey key;
    key.plugin_id = entry.plugin_id;
    key.plugin_version = entry.plugin_version;
    key.abi_version = entry.abi_version;
    key.manifest_node_id = manifest_node_id;
    key.cache_identity = cache_identity;
    key.executable_digest = executable_digest;
    key.protocol_version = protocol;
    key.environment_fingerprint = environment_fingerprint;
    key.generation = entry.generation == 0 ? 1 : entry.generation;

    openocean::process::ProcessWorkerSpec worker;
    worker.executable = executable.value();
    worker.pool_root = process_root;
    worker.protocol_version = protocol;
    worker.cache_identity = cache_identity;
    worker.executable_digest = executable_digest;
    worker.environment_fingerprint = environment_fingerprint;
    worker.init_timeout = std::chrono::milliseconds{30000};
    worker.run_timeout = std::chrono::milliseconds{120000};
    worker.control_timeout = std::chrono::milliseconds{5000};
    worker.max_stdout_bytes = 1024U * 1024U;
    worker.max_stderr_bytes = 256U * 1024U;
    worker.max_message_bytes = 4U * 1024U * 1024U;

    const auto capabilities = stub.value("capabilities", Json::object());
    if (capabilities.is_object() &&
        capabilities.value("shared_artifacts", false)) {
        worker.shared_artifacts = &artifact_store;
    }

    openocean::process::ProtocolWorkerRuntimeSpec spec;
    spec.pool_key = std::move(key);
    spec.worker = std::move(worker);
    spec.input_pin_id = "input";
    spec.output_pin_id = "output";
    spec.use_pool = true;
    spec.snapshot_attributes = package_runtime_facts(package, entry).snapshot_attributes;
    spec.snapshot_attributes["package.install_root"] = entry.install_root.string();

    auto status = openocean::process::validate_protocol_worker_runtime_spec(spec);
    if (!status.ok()) {
        return openocean::Result<openocean::process::ProtocolWorkerRuntimeSpec>::Error(
            std::move(status));
    }
    return openocean::Result<openocean::process::ProtocolWorkerRuntimeSpec>::Ok(
        std::move(spec));
}

[[nodiscard]] openocean::Result<openocean::blueprint::Graph> load_sample_graph(
    const fs::path& install_root) {
    const auto graph_path = install_root / "samples" / "graph.json";
    auto text = read_file_limited(graph_path,
                                  kMaxRuntimeHostJsonBytes,
                                  "samples/graph.json");
    if (text.is_error()) {
        return openocean::Result<openocean::blueprint::Graph>::Error(text.status());
    }

    auto raw = Json::parse(text.value(), nullptr, false);
    if (!raw.is_object()) {
        return openocean::Result<openocean::blueprint::Graph>::Error(host_status(
            openocean::ErrorCode::kJsonSyntax,
            "sample graph JSON is invalid",
            "samples/graph.json",
            "Regenerate the package sample graph."));
    }
    if (!raw.contains("id") && raw.contains("graph_id")) {
        raw["id"] = raw.value("graph_id", std::string{});
    }
    auto graph = openocean::blueprint::Graph::from_json(raw.dump());
    return openocean::Result<openocean::blueprint::Graph>::Ok(std::move(graph));
}

[[nodiscard]] openocean::Result<openocean::runtime::RunContext::DataPayload>
load_sample_payload(const fs::path& install_root) {
    const auto payload_path = install_root / "samples" / "input.json";
    auto text = read_file_limited(payload_path,
                                  kMaxRuntimeHostJsonBytes,
                                  "samples/input.json");
    if (text.is_error()) {
        return openocean::Result<openocean::runtime::RunContext::DataPayload>::Error(
            text.status());
    }
    const auto parsed = Json::parse(text.value(), nullptr, false);
    if (!parsed.is_object()) {
        return openocean::Result<openocean::runtime::RunContext::DataPayload>::Error(
            host_status(openocean::ErrorCode::kJsonSyntax,
                        "sample input JSON is invalid",
                        "samples/input.json",
                        "Regenerate the package sample input."));
    }
    auto payload_text = parsed.dump();
    return openocean::Result<openocean::runtime::RunContext::DataPayload>::Ok(
        openocean::runtime::RunContext::DataPayload(payload_text.begin(),
                                                    payload_text.end()));
}

[[nodiscard]] openocean::blueprint::Pin make_graph_pin(
    std::string id,
    openocean::blueprint::PinDirection direction,
    std::string schema_id) {
    openocean::blueprint::Pin pin;
    pin.id = std::move(id);
    pin.display_name = pin.id;
    pin.direction = direction;
    pin.kind = openocean::blueprint::PinKind::kData;
    pin.schema_id = std::move(schema_id);
    pin.contract_version = 1;
    pin.type_id = pin.schema_id + ".payload";
    return pin;
}

[[nodiscard]] openocean::Status patch_sample_graph(
    openocean::blueprint::Graph& graph,
    const openocean::plugin::PluginManifest& manifest,
    const openocean::process::ProtocolWorkerRuntimeSpec& spec) {
    if (graph.id.empty()) {
        return host_status(openocean::ErrorCode::kInvalidArgument,
                           "sample graph id is empty",
                           "samples/graph.json.id",
                           "Regenerate the SDK sample graph.");
    }
    if (graph.nodes.empty()) {
        return host_status(openocean::ErrorCode::kInvalidArgument,
                           "sample graph contains no nodes",
                           "samples/graph.json.nodes",
                           "Regenerate the SDK sample graph with one process worker node.");
    }

    const auto* manifest_node = manifest.find_node(spec.pool_key.manifest_node_id);
    if (manifest_node == nullptr) {
        return host_status(openocean::ErrorCode::kPluginError,
                           "manifest node from process stub is not present in manifest",
                           "manifest.nodes",
                           "Regenerate the package so manifest and process stub agree.");
    }

    bool patched = false;
    for (auto& node : graph.nodes) {
        if (node.manifest_node_id != spec.pool_key.manifest_node_id &&
            node.id != "sample_node") {
            continue;
        }
        node.manifest_node_id = spec.pool_key.manifest_node_id;
        node.display_name = node.display_name.empty() ? manifest_node->display_name
                                                      : node.display_name;
        node.plugin_id = spec.pool_key.plugin_id;
        node.plugin_version = spec.pool_key.plugin_version;
        node.abi_version = spec.pool_key.abi_version;
        node.contract_version = 1;
        node.adapter_id = openocean::process::protocol_worker_effective_cache_identity(
            spec.pool_key);
        node.adapter_version = spec.pool_key.protocol_version;
        if (node.input_mode.empty()) node.input_mode = "memory";
        if (node.streaming_mode.empty()) node.streaming_mode = "none";

        if (node.inputs.empty() && !manifest_node->input_schemas.empty()) {
            node.inputs.push_back(make_graph_pin("input",
                                                 openocean::blueprint::PinDirection::kInput,
                                                 manifest_node->input_schemas.front()));
        }
        if (!node.inputs.empty()) {
            node.inputs.front().id = "input";
            node.inputs.front().direction = openocean::blueprint::PinDirection::kInput;
            node.inputs.front().kind = openocean::blueprint::PinKind::kData;
            if (node.inputs.front().schema_id.empty() &&
                !manifest_node->input_schemas.empty()) {
                node.inputs.front().schema_id = manifest_node->input_schemas.front();
            }
            if (node.inputs.front().type_id.empty()) {
                node.inputs.front().type_id = node.inputs.front().schema_id + ".payload";
            }
        }

        if (node.outputs.empty() && !manifest_node->output_schemas.empty()) {
            node.outputs.push_back(make_graph_pin("output",
                                                  openocean::blueprint::PinDirection::kOutput,
                                                  manifest_node->output_schemas.front()));
        }
        if (!node.outputs.empty()) {
            node.outputs.front().id = "output";
            node.outputs.front().direction = openocean::blueprint::PinDirection::kOutput;
            node.outputs.front().kind = openocean::blueprint::PinKind::kData;
            if (node.outputs.front().schema_id.empty() &&
                !manifest_node->output_schemas.empty()) {
                node.outputs.front().schema_id = manifest_node->output_schemas.front();
            }
            if (node.outputs.front().type_id.empty()) {
                node.outputs.front().type_id = node.outputs.front().schema_id + ".payload";
            }
        }
        patched = true;
    }

    if (!patched) {
        return host_status(openocean::ErrorCode::kPluginNotFound,
                           "sample graph has no node for installed plugin",
                           "samples/graph.json.nodes",
                           "Regenerate the sample graph or install the matching plugin.");
    }
    return openocean::Status::Ok();
}

[[nodiscard]] openocean::compiler::CompileOptions sample_compile_options() {
    openocean::compiler::CompileOptions options;
    options.require_registered_pin_types = false;
    options.enforce_domain_order = false;
    options.require_external_input_adapters = false;
    options.enforce_streaming_contracts = false;
    options.enforce_payload_contracts = false;
    options.plan_id_prefix = "runtime-host-sample";
    return options;
}

int probe_store(const ProbeOptions& options) {
    const auto registry = read_registry(options.store_root);
    if (registry.is_error()) {
        std::cerr << registry.status().message() << "\n";
        return 2;
    }

    Json out;
    out["runtime"] = "openocean_runtime_host";
    out["version"] = openocean::library_version().to_string();
    out["store_root"] = options.store_root.string();
    out["package_count"] = registry.value()["packages"].size();
    out["packages"] = Json::array();
    for (const auto& entry : registry.value()["packages"]) {
        if (!entry.is_object()) continue;
        out["packages"].push_back(Json{
            {"plugin_id", entry.value("plugin_id", std::string{})},
            {"plugin_version", entry.value("plugin_version", std::string{})},
            {"abi_version", entry.value("abi_version", std::string{})},
            {"package_digest", entry.value("package_digest", std::string{})},
            {"install_root", entry.value("install_root", std::string{})},
        });
    }
    std::cout << out.dump() << "\n";
    return 0;
}

int run_sample(const RunSampleOptions& options) {
    auto entry = find_registry_entry(options.store_root,
                                     options.plugin_id,
                                     options.plugin_version);
    if (entry.is_error()) return emit_failure(entry.status(), 2, &options);

    auto package = openocean::plugin::inspect_apkg_package(entry.value().install_root);
    if (package.is_error()) return emit_failure(package.status(), 2, &options);

    if (package.value().manifest.plugin_id != entry.value().plugin_id ||
        package.value().manifest.version != entry.value().plugin_version ||
        package.value().manifest.abi_version != entry.value().abi_version) {
        return emit_failure(host_status(
                                openocean::ErrorCode::kPluginVersionMismatch,
                                "registry facts do not match installed package manifest",
                                "registry.json.packages",
                                "Reinstall the package into a clean plugin store."),
                            2,
                            &options);
    }

    auto stub = find_process_stub_json(package.value());
    if (stub.is_error()) return emit_failure(stub.status(), 2, &options);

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
    openocean::artifact::SharedArtifactStore artifact_store(budget,
                                                            entry.value().generation == 0
                                                                ? 1
                                                                : entry.value().generation);

    openocean::process::ProcessPoolPolicy policy;
    policy.max_workers = 1;
    policy.lease_timeout = std::chrono::milliseconds{5000};
    policy.idle_ttl = std::chrono::milliseconds{1000};
    policy.max_requests_per_worker = 1;
    policy.reset_after_run = false;
    openocean::process::ProcessPoolManager pool(policy);

    const auto process_root = snapshot_parent / ".openocean_runtime_host_process_pool";
    auto spec = build_protocol_runtime_spec(package.value(),
                                            entry.value(),
                                            stub.value(),
                                            process_root,
                                            artifact_store);
    if (spec.is_error()) return emit_failure(spec.status(), 2, &options);

    auto graph = load_sample_graph(entry.value().install_root);
    if (graph.is_error()) return emit_failure(graph.status(), 2, &options);

    auto patch_status = patch_sample_graph(graph.value(),
                                           package.value().manifest,
                                           spec.value());
    if (!patch_status.ok()) return emit_failure(patch_status, 2, &options);

    auto payload = load_sample_payload(entry.value().install_root);
    if (payload.is_error()) return emit_failure(payload.status(), 2, &options);

    openocean::runtime::NodeExecutorRegistry executors;
    openocean::process::ProtocolWorkerRuntimeOptions runtime_options;
    runtime_options.pool_manager = &pool;
    runtime_options.require_cache_identity = true;
    runtime_options.default_manifest_node_id = spec.value().pool_key.manifest_node_id;
    runtime_options.specs_by_manifest_node_id.emplace(spec.value().pool_key.manifest_node_id,
                                                      spec.value());
    runtime_options.default_inputs_by_node_id.emplace("sample_node", payload.value());

    auto install_status = openocean::process::install_protocol_worker_node_executor(
        executors,
        std::move(runtime_options));
    if (!install_status.ok()) return emit_failure(install_status, 2, &options);

    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    openocean::api::RunnerRequest request;
    request.graph = std::move(graph).value();
    request.compile_options = sample_compile_options();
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
    out["plugin_id"] = entry.value().plugin_id;
    out["plugin_version"] = entry.value().plugin_version;
    out["abi_version"] = entry.value().abi_version;
    out["package_digest"] = entry.value().package_digest;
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
