#include "openocean/plugin/runtime_resolver.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <chrono>
#include <fstream>
#include <sstream>
#include <system_error>
#include <utility>

namespace openocean::plugin {
namespace {

using Json = nlohmann::ordered_json;
namespace fs = std::filesystem;

constexpr std::uintmax_t kMaxResolverJsonBytes = 32ULL * 1024ULL * 1024ULL;

[[nodiscard]] Status resolver_status(ErrorCode code,
                                     std::string message,
                                     std::string field_path,
                                     std::string suggestion) {
    return Status::Error(code,
                         std::move(message),
                         "plugin_runtime_resolver",
                         {},
                         {},
                         std::move(field_path),
                         std::move(suggestion));
}

[[nodiscard]] Result<std::string> read_file_limited(const fs::path& path,
                                                    std::uintmax_t max_bytes,
                                                    std::string field_path) {
    std::error_code ec;
    if (!fs::exists(path, ec) || ec) {
        return Result<std::string>::Error(resolver_status(
            ErrorCode::kFileNotFound,
            "file does not exist: " + path.string(),
            std::move(field_path),
            "Pass an existing file path."));
    }
    if (!fs::is_regular_file(path, ec) || ec) {
        return Result<std::string>::Error(resolver_status(
            ErrorCode::kInvalidArgument,
            "path is not a regular file: " + path.string(),
            std::move(field_path),
            "Pass a regular file path."));
    }
    const auto size = fs::file_size(path, ec);
    if (ec || size > max_bytes) {
        return Result<std::string>::Error(resolver_status(
            ErrorCode::kResourceExhausted,
            "file is too large to read: " + path.string(),
            std::move(field_path),
            "Keep resolver JSON artifacts under the supported size limit."));
    }

    std::ifstream file(path, std::ios::binary);
    if (!file.is_open()) {
        return Result<std::string>::Error(resolver_status(
            ErrorCode::kIoError,
            "failed to open file: " + path.string(),
            std::move(field_path),
            "Check file permissions."));
    }
    std::ostringstream buffer;
    buffer << file.rdbuf();
    return Result<std::string>::Ok(buffer.str());
}

[[nodiscard]] Result<Json> read_registry_json(const fs::path& store_root) {
    auto text = read_file_limited(store_root / "registry.json",
                                  kMaxResolverJsonBytes,
                                  "registry.json");
    if (text.is_error()) return Result<Json>::Error(text.status());

    const auto registry = Json::parse(text.value(), nullptr, false);
    if (!registry.is_object() ||
        registry.value("format", std::string{}) != "openocean.plugin_store.v1" ||
        !registry.contains("packages") ||
        !registry["packages"].is_array()) {
        return Result<Json>::Error(resolver_status(
            ErrorCode::kJsonSyntax,
            "plugin store registry is invalid",
            "registry.json",
            "Install an .apkg with openocean_plugin_installer before resolving."));
    }
    return Result<Json>::Ok(registry);
}

[[nodiscard]] PluginStoreEntry entry_from_json(const fs::path& store_root,
                                               const Json& entry) {
    PluginStoreEntry out;
    out.plugin_id = entry.value("plugin_id", std::string{});
    out.plugin_version = entry.value("plugin_version", std::string{});
    out.abi_version = entry.value("abi_version", std::string{});
    out.package_digest = entry.value("package_digest", std::string{});
    out.install_root = entry.value("install_root", std::string{});
    if (out.install_root.is_relative()) out.install_root = store_root / out.install_root;
    out.generation = entry.value("generation", std::uint64_t{1});
    if (out.generation == 0) out.generation = 1;
    return out;
}

[[nodiscard]] bool path_inside_root(const fs::path& candidate, const fs::path& root) {
    std::error_code ec;
    const auto abs_candidate = fs::weakly_canonical(candidate, ec).lexically_normal();
    if (ec) return false;
    const auto abs_root = fs::weakly_canonical(root, ec).lexically_normal();
    if (ec) return false;

    auto candidate_it = abs_candidate.begin();
    auto root_it = abs_root.begin();
    for (; root_it != abs_root.end(); ++root_it, ++candidate_it) {
        if (candidate_it == abs_candidate.end() || *candidate_it != *root_it) {
            return false;
        }
    }
    return true;
}

[[nodiscard]] Result<Json> find_process_stub_json(const ApkgPackage& package) {
    for (const auto& file : package.files) {
        const auto rel = file.relative_path.generic_string();
        if (!rel.starts_with("stubs/process/") || file.relative_path.extension() != ".json") {
            continue;
        }
        const auto parsed = Json::parse(file.content, nullptr, false);
        if (parsed.is_object() &&
            parsed.value("target", std::string{}) == "process_worker") {
            return Result<Json>::Ok(parsed);
        }
    }
    return Result<Json>::Error(resolver_status(
        ErrorCode::kFieldMissing,
        "installed package has no process worker stub",
        "stubs/process",
        "Build the plugin package with process_worker executor metadata."));
}

[[nodiscard]] std::string digest_for_runtime_executable(const ApkgPackage& package,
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

[[nodiscard]] Result<fs::path> resolve_installed_executable(const fs::path& install_root,
                                                            const Json& stub) {
    const fs::path declared = stub.value("executable", std::string{});
    if (declared.empty()) {
        return Result<fs::path>::Error(resolver_status(
            ErrorCode::kFieldMissing,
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
        return Result<fs::path>::Error(resolver_status(
            ErrorCode::kFileNotFound,
            "installed process worker executable does not exist",
            "runtime.executable",
            "Rebuild and reinstall the package so runtime/<worker> is present."));
    }
    if (!path_inside_root(candidate, install_root)) {
        return Result<fs::path>::Error(resolver_status(
            ErrorCode::kInvalidArgument,
            "process worker executable is outside the installed package root",
            "runtime.executable",
            "Use a package-owned runtime executable, not an arbitrary external path."));
    }
    return Result<fs::path>::Ok(std::move(candidate));
}

struct PackageRuntimeFacts {
    std::map<std::string, std::string> snapshot_attributes;
};

[[nodiscard]] PackageRuntimeFacts package_runtime_facts(const ApkgPackage& package,
                                                        const PluginStoreEntry& entry) {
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

    facts.snapshot_attributes["package.stable_abi_version"] =
        metadata.value("stable_abi_version", std::string{});
    facts.snapshot_attributes["package.payload_encoding"] =
        metadata.value("payload_encoding", std::string{});

    if (metadata.contains("sdk_log") && metadata["sdk_log"].is_object()) {
        const auto& sdk_log = metadata["sdk_log"];
        facts.snapshot_attributes["sdk.log.enabled"] =
            sdk_log.value("enabled", false) ? "true" : "false";
        facts.snapshot_attributes["sdk.log.minimum_level"] =
            sdk_log.value("minimum_level", std::string{});
        facts.snapshot_attributes["sdk.log.relative_log_path"] =
            sdk_log.value("relative_log_path", std::string{});
        facts.snapshot_attributes["sdk.log.max_bytes_per_run"] =
            std::to_string(sdk_log.value("max_bytes_per_run", std::uint64_t{0}));
        facts.snapshot_attributes["sdk.log.capture_stdout"] =
            sdk_log.value("capture_stdout", false) ? "true" : "false";
        facts.snapshot_attributes["sdk.log.capture_stderr"] =
            sdk_log.value("capture_stderr", false) ? "true" : "false";
    }

    if (metadata.contains("interfaces") && metadata["interfaces"].is_array() &&
        !metadata["interfaces"].empty() && metadata["interfaces"][0].is_object()) {
        const auto& iface = metadata["interfaces"][0];
        facts.snapshot_attributes["stable_abi.version"] =
            metadata.value("stable_abi_version", std::string{});
        facts.snapshot_attributes["stable_abi.encoding"] =
            metadata.value("payload_encoding", std::string{});
        facts.snapshot_attributes["stable_abi.schema_id"] =
            iface.value("schema_id", std::string{});
        facts.snapshot_attributes["stable_abi.schema_version"] =
            iface.value("schema_version", std::string{});
        facts.snapshot_attributes["stable_abi.interface_hash"] =
            iface.value("interface_hash", std::string{});
    }
    return facts;
}

[[nodiscard]] Result<process::ProtocolWorkerRuntimeSpec> build_protocol_runtime_spec(
    const ApkgPackage& package,
    const PluginStoreEntry& entry,
    const Json& stub,
    const fs::path& process_root,
    artifact::SharedArtifactStore* artifact_store,
    const std::unordered_map<std::string, std::string>& environment) {
    auto executable = resolve_installed_executable(entry.install_root, stub);
    if (executable.is_error()) {
        return Result<process::ProtocolWorkerRuntimeSpec>::Error(executable.status());
    }

    const auto node_json = stub.value("node", Json::object());
    const auto manifest_node_id = node_json.is_object()
        ? node_json.value("id", std::string{})
        : std::string{};
    if (manifest_node_id.empty()) {
        return Result<process::ProtocolWorkerRuntimeSpec>::Error(resolver_status(
            ErrorCode::kFieldMissing,
            "process worker stub node id is missing",
            "stubs/process[].node.id",
            "Regenerate the package with SDK node metadata."));
    }

    const auto protocol = stub.value("protocol", std::string{});
    const auto cache_identity = stub.value("cache_identity_hint", std::string{});
    if (protocol.empty() || cache_identity.empty()) {
        return Result<process::ProtocolWorkerRuntimeSpec>::Error(resolver_status(
            ErrorCode::kFieldMissing,
            "process worker stub is missing protocol or cache identity",
            "stubs/process[]",
            "Regenerate the package with SDK process worker metadata."));
    }

    const auto executable_digest = digest_for_runtime_executable(package, executable.value());
    hashing::HashBuilder environment_hash;
    for (const auto& [key, value] : environment) {
        environment_hash.update(key);
        environment_hash.update(value);
    }
    const auto environment_fingerprint = environment.empty()
        ? std::string("env:none") : environment_hash.finalize().to_hex();

    process::ProcessPoolKey key;
    key.plugin_id = entry.plugin_id;
    key.plugin_version = entry.plugin_version;
    key.abi_version = entry.abi_version;
    key.manifest_node_id = manifest_node_id;
    key.cache_identity = cache_identity;
    key.executable_digest = executable_digest;
    key.protocol_version = protocol;
    key.environment_fingerprint = environment_fingerprint;
    key.generation = entry.generation;

    process::ProcessWorkerSpec worker;
    worker.executable = executable.value();
    worker.pool_root = process_root;
    worker.protocol_version = protocol;
    worker.cache_identity = cache_identity;
    worker.executable_digest = executable_digest;
    worker.environment_fingerprint = environment_fingerprint;
    worker.environment = environment;
    worker.init_timeout = std::chrono::milliseconds{30000};
    worker.run_timeout = std::chrono::milliseconds{120000};
    worker.control_timeout = std::chrono::milliseconds{5000};
    worker.max_stdout_bytes = 1024U * 1024U;
    worker.max_stderr_bytes = 256U * 1024U;
    worker.max_message_bytes = 4U * 1024U * 1024U;

    const auto capabilities = stub.value("capabilities", Json::object());
    if (capabilities.is_object() &&
        capabilities.value("shared_artifacts", false)) {
        if (artifact_store == nullptr) {
            return Result<process::ProtocolWorkerRuntimeSpec>::Error(resolver_status(
                ErrorCode::kInvalidArgument,
                "process worker requires shared artifacts but no store was provided",
                "shared_artifacts",
                "Provide a SharedArtifactStore for this runtime."));
        }
        worker.shared_artifacts = artifact_store;
    }

    process::ProtocolWorkerRuntimeSpec spec;
    spec.pool_key = std::move(key);
    spec.worker = std::move(worker);
    spec.input_pin_id = "input";
    spec.output_pin_id = "output";
    spec.use_pool = true;
    spec.snapshot_attributes = package_runtime_facts(package, entry).snapshot_attributes;
    spec.snapshot_attributes["package.install_root"] = entry.install_root.string();

    auto status = process::validate_protocol_worker_runtime_spec(spec);
    if (!status.ok()) {
        return Result<process::ProtocolWorkerRuntimeSpec>::Error(std::move(status));
    }
    return Result<process::ProtocolWorkerRuntimeSpec>::Ok(std::move(spec));
}

[[nodiscard]] blueprint::Pin make_graph_pin(std::string id,
                                            blueprint::PinDirection direction,
                                            std::string schema_id) {
    blueprint::Pin pin;
    pin.id = std::move(id);
    pin.display_name = pin.id;
    pin.direction = direction;
    pin.kind = blueprint::PinKind::kData;
    pin.schema_id = std::move(schema_id);
    pin.contract_version = 1;
    pin.type_id = pin.schema_id + ".payload";
    return pin;
}

}  // namespace

Result<std::vector<PluginStoreEntry>> list_installed_plugins(
    const fs::path& plugin_store_root) {
    auto registry = read_registry_json(plugin_store_root);
    if (registry.is_error()) {
        return Result<std::vector<PluginStoreEntry>>::Error(registry.status());
    }

    std::vector<PluginStoreEntry> entries;
    for (const auto& entry : registry.value()["packages"]) {
        if (!entry.is_object()) continue;
        entries.push_back(entry_from_json(plugin_store_root, entry));
    }
    return Result<std::vector<PluginStoreEntry>>::Ok(std::move(entries));
}

Result<PluginStoreEntry> find_installed_plugin(const fs::path& plugin_store_root,
                                               const std::string& plugin_id,
                                               const std::string& plugin_version) {
    auto entries = list_installed_plugins(plugin_store_root);
    if (entries.is_error()) return Result<PluginStoreEntry>::Error(entries.status());

    for (auto& entry : entries.value()) {
        if (entry.plugin_id != plugin_id) continue;
        if (!plugin_version.empty() && entry.plugin_version != plugin_version) continue;
        return Result<PluginStoreEntry>::Ok(std::move(entry));
    }

    return Result<PluginStoreEntry>::Error(resolver_status(
        ErrorCode::kPluginNotFound,
        plugin_version.empty()
            ? "plugin is not installed: " + plugin_id
            : "plugin is not installed: " + plugin_id + "@" + plugin_version,
        "registry.json.packages",
        "Build and install the plugin .apkg before resolving it."));
}

Result<ResolvedPluginRuntime> resolve_process_worker_runtime(
    const RuntimeResolveOptions& options) {
    auto entry = find_installed_plugin(options.plugin_store_root,
                                      options.plugin_id,
                                      options.plugin_version);
    if (entry.is_error()) return Result<ResolvedPluginRuntime>::Error(entry.status());

    auto package = inspect_apkg_package(entry.value().install_root);
    if (package.is_error()) return Result<ResolvedPluginRuntime>::Error(package.status());

    if (package.value().manifest.plugin_id != entry.value().plugin_id ||
        package.value().manifest.version != entry.value().plugin_version ||
        package.value().manifest.abi_version != entry.value().abi_version) {
        return Result<ResolvedPluginRuntime>::Error(resolver_status(
            ErrorCode::kPluginVersionMismatch,
            "registry facts do not match installed package manifest",
            "registry.json.packages",
            "Reinstall the package into a clean plugin store."));
    }

    auto stub = find_process_stub_json(package.value());
    if (stub.is_error()) return Result<ResolvedPluginRuntime>::Error(stub.status());

    auto spec = build_protocol_runtime_spec(package.value(),
                                            entry.value(),
                                            stub.value(),
                                            options.process_root,
                                            options.shared_artifacts,
                                            options.environment);
    if (spec.is_error()) return Result<ResolvedPluginRuntime>::Error(spec.status());

    ResolvedPluginRuntime resolved;
    resolved.entry = std::move(entry).value();
    resolved.package = std::move(package).value();
    resolved.spec = std::move(spec).value();
    return Result<ResolvedPluginRuntime>::Ok(std::move(resolved));
}

Result<blueprint::Graph> load_installed_sample_graph(const fs::path& plugin_store_root,
                                                     const std::string& plugin_id,
                                                     const std::string& plugin_version) {
    auto entry = find_installed_plugin(plugin_store_root, plugin_id, plugin_version);
    if (entry.is_error()) return Result<blueprint::Graph>::Error(entry.status());

    auto text = read_file_limited(entry.value().install_root / "samples" / "graph.json",
                                  kMaxResolverJsonBytes,
                                  "samples/graph.json");
    if (text.is_error()) return Result<blueprint::Graph>::Error(text.status());

    auto raw = Json::parse(text.value(), nullptr, false);
    if (!raw.is_object()) {
        return Result<blueprint::Graph>::Error(resolver_status(
            ErrorCode::kJsonSyntax,
            "sample graph JSON is invalid",
            "samples/graph.json",
            "Regenerate the package sample graph."));
    }
    if (!raw.contains("id") && raw.contains("graph_id")) {
        raw["id"] = raw.value("graph_id", std::string{});
    }
    return Result<blueprint::Graph>::Ok(blueprint::Graph::from_json(raw.dump()));
}

Result<runtime::RunContext::DataPayload> load_installed_sample_payload(
    const fs::path& plugin_store_root,
    const std::string& plugin_id,
    const std::string& plugin_version) {
    auto entry = find_installed_plugin(plugin_store_root, plugin_id, plugin_version);
    if (entry.is_error()) {
        return Result<runtime::RunContext::DataPayload>::Error(entry.status());
    }

    auto text = read_file_limited(entry.value().install_root / "samples" / "input.json",
                                  kMaxResolverJsonBytes,
                                  "samples/input.json");
    if (text.is_error()) return Result<runtime::RunContext::DataPayload>::Error(text.status());

    const auto parsed = Json::parse(text.value(), nullptr, false);
    if (!parsed.is_object()) {
        return Result<runtime::RunContext::DataPayload>::Error(resolver_status(
            ErrorCode::kJsonSyntax,
            "sample input JSON is invalid",
            "samples/input.json",
            "Regenerate the package sample input."));
    }
    auto payload_text = parsed.dump();
    return Result<runtime::RunContext::DataPayload>::Ok(
        runtime::RunContext::DataPayload(payload_text.begin(), payload_text.end()));
}

Status patch_graph_node_for_runtime(blueprint::Graph& graph,
                                    const PluginManifest& manifest,
                                    const process::ProtocolWorkerRuntimeSpec& spec,
                                    const std::string& fallback_node_id) {
    if (graph.id.empty()) {
        return resolver_status(ErrorCode::kInvalidArgument,
                               "graph id is empty",
                               "graph.id",
                               "Provide a stable graph id before running.");
    }
    if (graph.nodes.empty()) {
        return resolver_status(ErrorCode::kInvalidArgument,
                               "graph contains no nodes",
                               "graph.nodes",
                               "Add at least one process worker node.");
    }

    const auto* manifest_node = manifest.find_node(spec.pool_key.manifest_node_id);
    if (manifest_node == nullptr) {
        return resolver_status(ErrorCode::kPluginError,
                               "manifest node from process stub is not present in manifest",
                               "manifest.nodes",
                               "Regenerate the package so manifest and process stub agree.");
    }

    bool patched = false;
    for (auto& node : graph.nodes) {
        if (node.manifest_node_id != spec.pool_key.manifest_node_id &&
            node.id != fallback_node_id &&
            node.plugin_id != spec.pool_key.plugin_id) {
            continue;
        }
        node.manifest_node_id = spec.pool_key.manifest_node_id;
        node.display_name = node.display_name.empty() ? manifest_node->display_name
                                                      : node.display_name;
        node.plugin_id = spec.pool_key.plugin_id;
        node.plugin_version = spec.pool_key.plugin_version;
        node.abi_version = spec.pool_key.abi_version;
        node.contract_version = 1;
        node.adapter_id = process::protocol_worker_effective_cache_identity(spec.pool_key);
        node.adapter_version = spec.pool_key.protocol_version;
        if (node.input_mode.empty()) node.input_mode = "memory";
        if (node.streaming_mode.empty()) node.streaming_mode = "none";

        if (node.inputs.empty() && !manifest_node->input_schemas.empty()) {
            node.inputs.push_back(make_graph_pin("input",
                                                 blueprint::PinDirection::kInput,
                                                 manifest_node->input_schemas.front()));
        }
        if (!node.inputs.empty()) {
            node.inputs.front().id = "input";
            node.inputs.front().direction = blueprint::PinDirection::kInput;
            node.inputs.front().kind = blueprint::PinKind::kData;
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
                                                  blueprint::PinDirection::kOutput,
                                                  manifest_node->output_schemas.front()));
        }
        if (!node.outputs.empty()) {
            node.outputs.front().id = "output";
            node.outputs.front().direction = blueprint::PinDirection::kOutput;
            node.outputs.front().kind = blueprint::PinKind::kData;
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
        return resolver_status(ErrorCode::kPluginNotFound,
                               "graph has no node for installed plugin",
                               "graph.nodes",
                               "Add a node matching the installed plugin manifest_node_id.");
    }
    return Status::Ok();
}

compiler::CompileOptions relaxed_runtime_compile_options(std::string plan_id_prefix) {
    compiler::CompileOptions options;
    options.require_registered_pin_types = false;
    options.enforce_domain_order = false;
    options.require_external_input_adapters = false;
    options.enforce_streaming_contracts = false;
    options.enforce_payload_contracts = false;
    options.plan_id_prefix = std::move(plan_id_prefix);
    return options;
}

}  // namespace openocean::plugin
