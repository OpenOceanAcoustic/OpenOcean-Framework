#include "openocean/plugin/certification.hpp"
#include "openocean/version.hpp"

#include <nlohmann/json.hpp>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>

namespace {
namespace fs = std::filesystem;
using Json = nlohmann::ordered_json;

struct Options {
    fs::path package_root;
    fs::path json_output;
    fs::path isolation_root;
    fs::path formal_store_root;
    openocean::plugin::ApkgValidationProfile profile =
        openocean::plugin::ApkgValidationProfile::kStatic;
};

void usage(std::ostream& out) {
    out << "Usage:\n"
        << "  openocean_apkg_validator validate <package.apkg>"
           " [--profile static|install|health|smoke|fault|resource|full]"
           " [--isolation-root <dir>] [--formal-store <dir>] [--json <result.json>]\n";
}

bool parse_args(int argc, const char* const* argv, Options& options, std::string& error) {
    if (argc < 3) {
        error = "validate requires <package.apkg>";
        return false;
    }
    options.package_root = argv[2];
    for (int index = 3; index < argc; ++index) {
        const std::string arg = argv[index];
        auto value = [&](const char* name) -> const char* {
            if (index + 1 >= argc) {
                error = std::string(name) + " requires a value";
                return nullptr;
            }
            return argv[++index];
        };
        if (arg == "--json") {
            const auto* text = value("--json");
            if (text == nullptr) return false;
            options.json_output = text;
        } else if (arg == "--profile") {
            const auto* text = value("--profile");
            if (text == nullptr) return false;
            auto parsed = openocean::plugin::parse_apkg_validation_profile(text);
            if (parsed.is_error()) {
                error = parsed.status().message();
                return false;
            }
            options.profile = parsed.value();
        } else if (arg == "--isolation-root") {
            const auto* text = value("--isolation-root");
            if (text == nullptr) return false;
            options.isolation_root = text;
        } else if (arg == "--formal-store") {
            const auto* text = value("--formal-store");
            if (text == nullptr) return false;
            options.formal_store_root = text;
        } else {
            error = "unknown argument: " + arg;
            return false;
        }
    }
    return true;
}

bool write_json(const fs::path& path, const Json& value, std::string& error) {
    std::error_code ec;
    if (path.has_parent_path()) fs::create_directories(path.parent_path(), ec);
    if (ec) {
        error = "failed to create report directory: " + ec.message();
        return false;
    }
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    if (!file.is_open()) {
        error = "failed to open report file";
        return false;
    }
    file << value.dump(2) << '\n';
    return file.good();
}

int validate(const Options& cli) {
    openocean::plugin::ApkgValidationOptions options;
    options.package_root = cli.package_root;
    options.profile = cli.profile;
    options.isolation_root = cli.isolation_root;
    options.forbidden_plugin_store_root = cli.formal_store_root;
    if (options.profile != openocean::plugin::ApkgValidationProfile::kStatic &&
        options.isolation_root.empty()) {
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        options.isolation_root = fs::temp_directory_path() /
            ("openocean_apkg_validator_" + std::to_string(stamp));
    }

    auto report = openocean::plugin::ApkgValidator{}.validate(options);
    auto json = openocean::plugin::apkg_validation_report_to_json(report);
    json["tool"] = "openocean_apkg_validator";

    // Preserve the v1 CLI fact types while the reusable report keeps facts textual.
    if (json.contains("facts") && json["facts"].is_object()) {
        auto& facts = json["facts"];
        for (const auto* key : {"has_process_stub", "has_runtime_binary",
                                "has_editor_yaml", "has_test_payload", "has_sdk_log"}) {
            if (facts.contains(key) && facts[key].is_string()) {
                facts[key] = facts[key].get<std::string>() == "true";
            }
        }
        if (facts.contains("interface_count") && facts["interface_count"].is_string()) {
            facts["interface_count"] = std::stoull(facts["interface_count"].get<std::string>());
        }
    }

    if (!cli.json_output.empty()) {
        std::string error;
        if (!write_json(cli.json_output, json, error)) {
            std::cerr << error << '\n';
            return 2;
        }
    }
    std::cout << json.dump(2) << '\n';
    return report.ok() ? 0 : 1;
}
}  // namespace

int main(int argc, const char* const* argv) try {
    if (argc < 2) {
        usage(std::cerr);
        return 2;
    }
    const std::string command = argv[1];
    if (command == "--version") {
        std::cout << openocean::product_version_banner("openocean_apkg_validator") << '\n';
        return 0;
    }
    if (command == "--help" || command == "-h") {
        usage(std::cout);
        return 0;
    }
    if (command != "validate") {
        std::cerr << "unknown command: " << command << '\n';
        usage(std::cerr);
        return 2;
    }
    Options options;
    std::string error;
    if (!parse_args(argc, argv, options, error)) {
        std::cerr << error << '\n';
        usage(std::cerr);
        return 2;
    }
    return validate(options);
} catch (const std::exception& error) {
    std::cerr << "OpenOcean command failed: " << error.what() << '\n';
    return 1;
} catch (...) {
    std::cerr << "OpenOcean command failed with an unknown exception\n";
    return 1;
}
