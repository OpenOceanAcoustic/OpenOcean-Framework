#include <algorithm>
#include <cstdlib>
#include <limits>
#include <nlohmann/json.hpp>
#include <system_error>

#include "openocean/hashing/hash_builder.hpp"
#include "openocean/identity/semantic_value.hpp"
#include "openocean/io/path_encoding.hpp"
#include "openocean/plugin/runtime_resolver.hpp"

namespace openocean::plugin {
namespace {
namespace fs = std::filesystem;

Status python_resolver_error(ErrorCode code, std::string message, std::string field) {
    return Status::Error(
        code, std::move(message), "plugin.python_resolver", {}, {}, std::move(field),
        "Rebuild/install the locked Python package and configure a valid interpreter.");
}

Result<fs::path> owned_script(const PluginStoreEntry& entry, const std::string& relative) {
    const auto declared = io::path_from_utf8(relative);
    if (declared.empty() || declared.is_absolute() || declared.extension() != ".py" ||
        relative.find('\0') != std::string::npos || declared.begin()->string() != "runtime") {
        return Result<fs::path>::Error(python_resolver_error(
            ErrorCode::kInvalidArgument,
            "Python entrypoint must be a package-owned runtime/*.py file", "execution.entrypoint"));
    }
    for (const auto& component : declared)
        if (component == "..")
            return Result<fs::path>::Error(python_resolver_error(
                ErrorCode::kInvalidArgument, "Python entrypoint escapes its package",
                "execution.entrypoint"));
    std::error_code ec;
    const auto root = fs::canonical(entry.install_root, ec);
    if (ec)
        return Result<fs::path>::Error(python_resolver_error(
            ErrorCode::kFileNotFound, "installed package root is unavailable", "install_root"));
    const auto script = fs::canonical(root / declared, ec);
    if (ec || !fs::is_regular_file(script, ec))
        return Result<fs::path>::Error(
            python_resolver_error(ErrorCode::kFileNotFound, "packaged Python entrypoint is missing",
                                  "execution.entrypoint"));
    const auto rel = script.lexically_relative(root);
    if (rel.empty() || rel.is_absolute() || *rel.begin() == "..")
        return Result<fs::path>::Error(python_resolver_error(
            ErrorCode::kInvalidArgument, "Python entrypoint resolves outside its installed package",
            "execution.entrypoint"));
    return Result<fs::path>::Ok(script);
}

Result<fs::path> configured_interpreter(const RuntimeResolveOptions& options) {
    std::string explicit_path;
    if (const auto it = options.environment.find("OPENOCEAN_PYTHON_EXECUTABLE");
        it != options.environment.end())
        explicit_path = it->second;
    else if (const auto* value = std::getenv("OPENOCEAN_PYTHON_EXECUTABLE"))
        explicit_path = value;
    if (!explicit_path.empty()) return Result<fs::path>::Ok(io::path_from_utf8(explicit_path));
    std::string search_path;
    if (const auto it = options.environment.find("PATH"); it != options.environment.end())
        search_path = it->second;
    else if (const auto* value = std::getenv("PATH"))
        search_path = value;
#ifdef _WIN32
    constexpr char separator = ';';
    const std::vector<std::string> names{"python.exe", "python3.exe"};
#else
    constexpr char separator = ':';
    const std::vector<std::string> names{"python3", "python"};
#endif
    std::size_t start = 0;
    while (start < search_path.size()) {
        const auto end = search_path.find(separator, start);
        const auto segment = search_path.substr(start, end - start);
        // Empty PATH components must not select an interpreter from mutable cwd.
        if (!segment.empty()) {
            const auto directory = io::path_from_utf8(segment);
            if (directory.is_absolute()) {
                for (const auto& name : names) {
                    const auto candidate = directory / name;
                    std::error_code ec;
                    if (fs::is_regular_file(candidate, ec) && !ec)
                        return Result<fs::path>::Ok(candidate);
                }
            }
        }
        if (end == std::string::npos) break;
        start = end + 1;
    }
    return Result<fs::path>::Error(python_resolver_error(
        ErrorCode::kFileNotFound, "no configured Python interpreter exists on PATH",
        "python_executable"));
}

Status validate_python_node_identity(const std::string& plugin_id, const std::string& version,
                                     const std::string& manifest_id,
                                     const ResolvedPythonRuntime& resolved) {
    if (plugin_id != resolved.entry.plugin_id || version != resolved.entry.plugin_version ||
        manifest_id != resolved.manifest_node_id ||
        !resolved.package.manifest.find_node(manifest_id)) {
        return python_resolver_error(ErrorCode::kPluginVersionMismatch,
                                     "Python node does not match the exact installed package",
                                     "node.plugin_identity");
    }
    return Status::Ok();
}
}  // namespace

Result<ResolvedPythonRuntime> resolve_python_worker_runtime(const RuntimeResolveOptions& options,
                                                            const std::string& manifest_node_id) {
    if (options.process_root.empty())
        return Result<ResolvedPythonRuntime>::Error(python_resolver_error(
            ErrorCode::kInvalidArgument, "Python runtime requires a run-owned process root",
            "process_root"));
    auto entry =
        find_installed_plugin(options.plugin_store_root, options.plugin_id, options.plugin_version);
    if (!entry.ok()) return Result<ResolvedPythonRuntime>::Error(entry.status());
    auto package = inspect_for_preparation(entry.value(), options.inspection);
    if (!package.ok()) return Result<ResolvedPythonRuntime>::Error(package.status());
    if (package.value().package_digest != entry.value().package_digest)
        return Result<ResolvedPythonRuntime>::Error(python_resolver_error(
            ErrorCode::kCacheCorrupt,
            "installed Python package identity differs from the registry lock", "package_digest"));
    const auto descriptor = std::find_if(
        package.value().files.begin(), package.value().files.end(), [](const auto& file) {
            return file.relative_path.generic_string() == "package-spec.json";
        });
    if (descriptor == package.value().files.end())
        return Result<ResolvedPythonRuntime>::Error(python_resolver_error(
            ErrorCode::kFieldMissing, "Python package lacks canonical descriptor",
            "package-spec.json"));
    auto specification = plugin_package_spec_from_json(descriptor->content);
    if (!specification.ok()) return Result<ResolvedPythonRuntime>::Error(specification.status());
    const auto& execution = specification.value().execution;
    if (execution.kind != PackageExecutionKind::kPythonWorker)
        return Result<ResolvedPythonRuntime>::Error(python_resolver_error(
            ErrorCode::kInvalidArgument, "package does not declare Python worker execution",
            "execution.kind"));
    const auto* manifest_node = package.value().manifest.find_node(manifest_node_id);
    if (!manifest_node)
        return Result<ResolvedPythonRuntime>::Error(python_resolver_error(
            ErrorCode::kPluginNotFound, "Python node is absent from its package manifest",
            "manifest_node_id"));
    auto script = owned_script(entry.value(), execution.entrypoint);
    if (!script.ok()) return Result<ResolvedPythonRuntime>::Error(script.status());
    auto interpreter = configured_interpreter(options);
    if (!interpreter.ok()) return Result<ResolvedPythonRuntime>::Error(interpreter.status());
    python::PythonWorkerSpec worker;
    worker.python_executable = interpreter.value();
    worker.worker_script = script.value();
    auto environment_identity =
        identity::fingerprint_value("openocean.python_package_environment.v3",
                                    nlohmann::json{{"plugin_id", entry.value().plugin_id},
                                                   {"version", entry.value().plugin_version}});
    if (!environment_identity.ok())
        return Result<ResolvedPythonRuntime>::Error(environment_identity.status());
    worker.environment_spec.environment_id = environment_identity.value().to_hex();
    worker.environment_spec.python_executable = interpreter.value();
    worker.environment_spec.environment = options.environment;
    worker.environment_spec.environment["PYTHONNOUSERSITE"] = "1";
    worker.environment_spec.environment["PYTHONDONTWRITEBYTECODE"] = "1";
    worker.environment_spec.environment["PYTHONPATH"] = "";
    const auto runtime_root = entry.value().install_root / "runtime";
    worker.environment_spec.python_path_entries = {runtime_root};
    // The bundle owns its generated SDK and model modules; no ambient repo import.
    std::error_code ec;
    const auto python_root = runtime_root / "python";
    if (fs::is_directory(python_root, ec) && !ec)
        worker.environment_spec.python_path_entries.push_back(python_root);
    auto environment = python::PythonEnvResolver{}.resolve_worker_environment(worker);
    if (!environment.ok()) return Result<ResolvedPythonRuntime>::Error(environment.status());
    worker.python_executable = environment.value().python_executable;
    worker.environment_spec.python_executable = worker.python_executable;
    if (execution.timeout_ms > static_cast<std::uint64_t>(std::numeric_limits<long long>::max()))
        return Result<ResolvedPythonRuntime>::Error(
            python_resolver_error(ErrorCode::kInvalidArgument,
                                  "Python worker timeout is out of range", "execution.timeout_ms"));
    worker.timeout = std::chrono::milliseconds(static_cast<long long>(execution.timeout_ms));
    worker.max_stdout_bytes = execution.max_stdout_bytes;
    worker.max_stderr_bytes = execution.max_stderr_bytes;
    worker.max_message_bytes = execution.max_stdout_bytes;
    worker.pipe_contract.max_message_bytes = worker.max_message_bytes;
    if (!manifest_node->output_ports.empty())
        worker.output_pin_id = manifest_node->output_ports.front().id;
    hashing::HashBuilder hash;
    for (const auto& identity : {std::string("openocean.packaged-python.v1:host-solver-grant.v1"),
                                 entry.value().package_digest, manifest_node_id,
                                 execution.entrypoint, environment.value().fingerprint}) {
        hash.update_canonical_u64(identity.size());
        hash.update(identity);
    }
    hash.update_canonical_u64(entry.value().generation);
    worker.cache_identity = "packaged-python:" + hash.finalize().to_hex();
    worker.staging_root = options.process_root / "python" / worker.cache_identity.substr(16);
    worker.allowed_artifact_roots = options.allowed_artifact_roots;
    worker.allowed_artifact_roots.push_back(options.process_root);
    worker.allowed_artifact_roots.push_back(worker.staging_root);
    const auto valid = python::validate_python_worker_spec(worker);
    if (!valid.ok()) return Result<ResolvedPythonRuntime>::Error(valid);
    return Result<ResolvedPythonRuntime>::Ok({std::move(entry).value(), std::move(package).value(),
                                              manifest_node_id, std::move(worker)});
}

Status patch_graph_node_for_python_runtime(blueprint::Graph& graph,
                                           const ResolvedPythonRuntime& resolved,
                                           const std::string& node_id) {
    auto* node = graph.find_node(node_id);
    if (!node)
        return python_resolver_error(ErrorCode::kPluginNotFound,
                                     "target Python graph node does not exist", "node_id");
    const auto valid = validate_python_node_identity(node->plugin_id, node->plugin_version,
                                                     node->manifest_node_id, resolved);
    if (!valid.ok()) return valid;
    // Typed pins and neighbouring instances are immutable during runtime preparation.
    if (node->input_mode.empty()) node->input_mode = "memory";
    if (node->streaming_mode.empty()) node->streaming_mode = "none";
    node->abi_version = resolved.entry.abi_version;
    node->adapter_id = resolved.spec.cache_identity;
    node->adapter_version = std::string(python::kPythonProtocolVersion);
    return Status::Ok();
}

Status patch_plan_node_for_python_runtime(compiler::PlanNode& node,
                                          const ResolvedPythonRuntime& resolved) {
    const auto valid = validate_python_node_identity(node.plugin_id, node.plugin_version,
                                                     node.manifest_node_id, resolved);
    if (!valid.ok()) return valid;
    if (node.input_mode.empty()) node.input_mode = "memory";
    if (node.streaming_mode.empty()) node.streaming_mode = "none";
    node.abi_version = resolved.entry.abi_version;
    node.adapter_id = resolved.spec.cache_identity;
    node.adapter_version = std::string(python::kPythonProtocolVersion);
    return Status::Ok();
}
}  // namespace openocean::plugin
