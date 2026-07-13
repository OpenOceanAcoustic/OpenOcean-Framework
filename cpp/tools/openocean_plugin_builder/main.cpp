#include "openocean/plugin/sdk.hpp"

#include <filesystem>
#include <iostream>
#include <string>

namespace {

void print_usage(std::ostream& out) {
    out << "Usage:\n"
        << "  openocean_plugin_builder arithmetic --output <package.apkg>\n"
        << "  openocean_plugin_builder core-chain --output <package.apkg> --worker <oo_process_pool_mock_worker>\n"
        << "  openocean_plugin_builder bellhop --output <package.apkg> --worker <OpenOceanBellhopWorker>\n"
        << "  openocean_plugin_builder pack <package-directory.apkg> --output <archive.apkg>\n"
        << "  openocean_plugin_builder inspect <package.apkg>\n";
}

std::filesystem::path value_after(int argc,
                                  const char* const* argv,
                                  const std::string& flag) {
    for (int i = 0; i + 1 < argc; ++i) {
        if (argv[i] == flag) return std::filesystem::path(argv[i + 1]);
    }
    return {};
}

}  // namespace

int main(int argc, const char* const* argv) {
    using namespace openocean;
    using namespace openocean::plugin;

    if (argc < 2) {
        print_usage(std::cerr);
        return 2;
    }

    const std::string command = argv[1];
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

    if (command == "bellhop") {
        const auto output = value_after(argc, argv, "--output");
        const auto worker = value_after(argc, argv, "--worker");
        if (output.empty()) {
            std::cerr << "missing --output <package.apkg>\n";
            return 2;
        }
        if (worker.empty()) {
            std::cerr << "missing --worker <OpenOceanBellhopWorker>\n";
            return 2;
        }
        auto package = build_bellhop2d_process_worker_package(worker.string());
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
        std::cout << package.manifest.plugin_id << "@"
                  << package.manifest.version
                  << " digest=" << package.package_digest
                  << " files=" << package.files.size() << "\n";
        return 0;
    }

    print_usage(std::cerr);
    return 2;
}
