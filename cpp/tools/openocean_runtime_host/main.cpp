#include "openocean/version.hpp"

#include <nlohmann/json.hpp>

#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>

namespace {

using Json = nlohmann::ordered_json;

void print_usage(std::ostream& out) {
    out << "Usage:\n"
        << "  openocean_runtime_host --help\n"
        << "  openocean_runtime_host probe --store <plugin-store>\n";
}

struct ProbeOptions {
    std::filesystem::path store_root;
};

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

bool read_file(const std::filesystem::path& path,
               std::string& text,
               std::string& error) {
    std::error_code ec;
    if (!std::filesystem::exists(path, ec) || ec) {
        error = "registry.json does not exist: " + path.string();
        return false;
    }
    if (!std::filesystem::is_regular_file(path, ec) || ec) {
        error = "registry.json is not a regular file: " + path.string();
        return false;
    }
    std::ifstream file(path, std::ios::binary);
    if (!file.is_open()) {
        error = "failed to open registry.json: " + path.string();
        return false;
    }
    std::ostringstream buffer;
    buffer << file.rdbuf();
    text = buffer.str();
    return true;
}

int probe_store(const ProbeOptions& options) {
    const auto registry_path = options.store_root / "registry.json";
    std::string text;
    std::string error;
    if (!read_file(registry_path, text, error)) {
        std::cerr << error << "\n";
        return 2;
    }

    const auto registry = Json::parse(text, nullptr, false);
    if (!registry.is_object() ||
        registry.value("format", std::string{}) != "openocean.plugin_store.v1" ||
        !registry.contains("packages") ||
        !registry["packages"].is_array()) {
        std::cerr << "plugin store registry is invalid\n";
        return 2;
    }

    Json out;
    out["runtime"] = "openocean_runtime_host";
    out["version"] = openocean::library_version().to_string();
    out["store_root"] = options.store_root.string();
    out["package_count"] = registry["packages"].size();
    out["packages"] = Json::array();
    for (const auto& entry : registry["packages"]) {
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

    std::cerr << "unknown command: " << command << "\n";
    print_usage(std::cerr);
    return 1;
}
