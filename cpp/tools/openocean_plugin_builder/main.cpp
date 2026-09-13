#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>

#include "openocean/hashing/sha256.hpp"
#include "openocean/plugin/sdk.hpp"
#include "openocean/version.hpp"

namespace {

void print_usage(std::ostream& out) {
    out << "Usage:\n"
        << "  openocean_plugin_builder arithmetic --output <package.apkg>\n"
        << "  openocean_plugin_builder core-chain --output <package.apkg> --worker "
           "<oo_process_pool_mock_worker>\n"
        << "  openocean_plugin_builder build --spec <package-spec.json> --output <archive.apkg> "
           "[--bundle-dependencies <plugin-store>]\n"
        << "  openocean_plugin_builder pack <package-directory.apkg> --output <archive.apkg>\n"
        << "  openocean_plugin_builder inspect <package.apkg>\n";
}

std::filesystem::path value_after(int argc, const char* const* argv, const std::string& flag) {
    for (int i = 0; i + 1 < argc; ++i) {
        if (argv[i] == flag) return std::filesystem::path(argv[i + 1]);
    }
    return {};
}

void print_status(const openocean::Status& status) {
    std::cerr << status.message();
    if (!status.field_path().empty()) std::cerr << " [" << status.field_path() << "]";
    if (!status.suggestion().empty()) std::cerr << "\n" << status.suggestion();
    std::cerr << "\n";
}

}  // namespace

int main(int argc, const char* const* argv) try {
    using namespace openocean;
    using namespace openocean::plugin;

    if (argc < 2) {
        print_usage(std::cerr);
        return 2;
    }

    const std::string command = argv[1];
    if (command == "--version") {
        std::cout << product_version_banner("openocean_plugin_builder") << '\n';
        return 0;
    }
    if (command == "build") {
        const auto spec_path = value_after(argc, argv, "--spec");
        const auto output = value_after(argc, argv, "--output");
        if (spec_path.empty() || output.empty()) {
            std::cerr << "build requires --spec <package-spec.json> and --output <archive.apkg>\n";
            return 2;
        }
        std::ifstream input(spec_path, std::ios::binary);
        if (!input) {
            std::cerr << "cannot read package spec: " << spec_path.string() << "\n";
            return 1;
        }
        std::ostringstream buffer;
        buffer << input.rdbuf();
        auto parsed = plugin_package_spec_from_json(buffer.str());
        if (parsed.is_error()) {
            std::cerr << parsed.status().message() << "\n";
            return 1;
        }
        auto spec = std::move(parsed).value();
        if (spec.execution.kind == PackageExecutionKind::kBlueprintProgram) {
            CompositeApkgBuildOptions composite_options;
            composite_options.authoring_root = std::filesystem::absolute(spec_path).parent_path();
            composite_options.dependency_store_root =
                value_after(argc, argv, "--bundle-dependencies");
            composite_options.bundle_dependencies =
                !composite_options.dependency_store_root.empty();
            auto built = build_composite_apkg_archive(spec, output, composite_options);
            if (built.is_error()) {
                print_status(built.status());
                return 1;
            }
            std::cout << "built " << output.string() << " digest=" << built.value().package_digest
                      << "\n";
            return 0;
        }
        if (!std::filesystem::is_regular_file(spec.execution.source_executable)) {
            std::cerr << "package spec source executable does not exist\n";
            return 1;
        }
        const auto sdk_kind = spec.execution.kind == PackageExecutionKind::kPythonWorker
                                  ? SdkExecutorKind::kPythonPydantic
                              : spec.execution.kind == PackageExecutionKind::kNativeWorker
                                  ? SdkExecutorKind::kProcessWorker
                                  : SdkExecutorKind::kCommandExecutable;
        auto package = build_sdk_package_from_spec(
            spec.plugin.spec, sdk_kind, spec.execution.source_executable.string(),
            spec.execution.kind == PackageExecutionKind::kNativeWorker, spec.plugin.sdk_log);
        if (spec.execution.kind == PackageExecutionKind::kGenericCli) {
            for (auto& descriptor : package.stubs.descriptors) {
                if (descriptor.target != PluginStubTarget::kCommandExecutable) continue;
                auto body = nlohmann::ordered_json::parse(descriptor.body_json, nullptr, false);
                if (!body.is_object()) {
                    std::cerr << "generated command descriptor is invalid\n";
                    return 1;
                }
                body["executable"] = spec.execution.entrypoint;
                body["arguments"] = spec.execution.cli.argv_template;
                body["timeout_ms"] = spec.execution.timeout_ms;
                body["max_stdout_bytes"] = spec.execution.max_stdout_bytes;
                body["max_stderr_bytes"] = spec.execution.max_stderr_bytes;
                body["staging"]["input_via_stdin"] = spec.execution.cli.stdin_json;
                body["staging"]["output_from_stdout"] = spec.execution.cli.stdout_json;
                body["staging"]["require_json_input"] = true;
                body["staging"]["require_json_output"] = spec.execution.cli.stdout_json;
                body["staging"]["output_file"] = spec.execution.cli.output_file_field.empty()
                                                     ? "output.json"
                                                     : spec.execution.cli.output_file_field;
                descriptor.body_json = body.dump();
            }
        }
        package.license_text = spec.plugin.license_text;
        package.certification_fault_fixture = spec.plugin.certification_fault_fixture;
        ApkgBuildOptions build_options;
        if (spec.execution.kind == PackageExecutionKind::kPythonWorker &&
            spec.execution.runtime_files.empty()) {
            std::ifstream source(spec.execution.source_executable, std::ios::binary);
            std::ostringstream bytes;
            bytes << source.rdbuf();
            if (!source || !bytes) {
                std::cerr << "cannot read Python worker source\n";
                return 1;
            }
            spec.execution.runtime_files.push_back(
                PackageRuntimeFile{spec.execution.source_executable, spec.execution.entrypoint,
                                   openocean::hashing::sha256(bytes.str())});
        }
        auto runtime_files = read_package_runtime_files(spec.execution);
        if (runtime_files.is_error()) {
            print_status(runtime_files.status());
            return 1;
        }
        build_options.additional_files = std::move(runtime_files).value();
        for (auto& runtime_file : spec.execution.runtime_files) runtime_file.source_path.clear();
        spec.execution.source_executable.clear();
        package.package_spec_json = plugin_package_spec_to_json(spec).dump();

        const auto nonce = std::chrono::steady_clock::now().time_since_epoch().count();
        const auto directory = std::filesystem::temp_directory_path() /
                               ("openocean-apkg-build-" + std::to_string(nonce) + ".apkg");
        std::error_code ec;
        if (std::filesystem::exists(directory, ec) || std::filesystem::exists(output, ec)) {
            std::cerr << "build output or staging directory already exists\n";
            return 1;
        }
        auto built = build_apkg_package(package, directory, build_options);
        if (built.is_error()) {
            std::filesystem::remove_all(directory, ec);
            print_status(built.status());
            return 1;
        }
        auto packed = pack_apkg_archive(directory, output);
        std::filesystem::remove_all(directory, ec);
        if (packed.is_error()) {
            std::cerr << packed.status().message() << "\n";
            return 1;
        }
        std::cout << "built " << output.string() << " digest=" << packed.value().package_digest
                  << "\n";
        return 0;
    }
    if (command == "pack") {
        if (argc < 3) {
            std::cerr << "missing <package-directory.apkg>\n";
            return 2;
        }
        const auto output = value_after(argc, argv, "--output");
        if (output.empty()) {
            std::cerr << "missing --output <archive.apkg>\n";
            return 2;
        }
        auto packed = pack_apkg_archive(argv[2], output);
        if (packed.is_error()) {
            std::cerr << packed.status().message() << "\n";
            return 1;
        }
        std::cout << "packed " << packed.value().package_root.string()
                  << " digest=" << packed.value().package_digest << "\n";
        return 0;
    }
    if (command == "arithmetic") {
        const auto output = value_after(argc, argv, "--output");
        if (output.empty()) {
            std::cerr << "missing --output <package.apkg>\n";
            return 2;
        }
        auto package = build_arithmetic_example_plugin_package();
        auto built = build_apkg_package(package, output);
        if (built.is_error()) {
            std::cerr << built.status().message() << "\n";
            return 1;
        }
        std::cout << "built " << built.value().package_root.string()
                  << " digest=" << built.value().package_digest << "\n";
        return 0;
    }

    if (command == "core-chain") {
        const auto output = value_after(argc, argv, "--output");
        const auto worker = value_after(argc, argv, "--worker");
        if (output.empty()) {
            std::cerr << "missing --output <package.apkg>\n";
            return 2;
        }
        if (worker.empty()) {
            std::cerr << "missing --worker <oo_process_pool_mock_worker>\n";
            return 2;
        }
        auto package = build_core_chain_process_worker_package(worker.string());
        auto built = build_apkg_package(package, output);
        if (built.is_error()) {
            std::cerr << built.status().message() << "\n";
            return 1;
        }
        std::cout << "built " << built.value().package_root.string()
                  << " digest=" << built.value().package_digest << "\n";
        return 0;
    }

    if (command == "inspect") {
        if (argc < 3) {
            std::cerr << "missing <package.apkg>\n";
            return 2;
        }
        auto inspected = inspect_apkg_package(argv[2]);
        if (inspected.is_error()) {
            std::cerr << inspected.status().message() << "\n";
            return 1;
        }
        const auto& package = inspected.value();
        std::cout << package.manifest.plugin_id << "@" << package.manifest.version
                  << " digest=" << package.package_digest << " files=" << package.files.size()
                  << "\n";
        return 0;
    }

    print_usage(std::cerr);
    return 2;
} catch (const std::exception& error) {
    std::cerr << "OpenOcean command failed: " << error.what() << '\n';
    return 1;
} catch (...) {
    std::cerr << "OpenOcean command failed with an unknown exception\n";
    return 1;
}
