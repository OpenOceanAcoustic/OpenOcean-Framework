#include "openocean/base/status.hpp"
#include "openocean/plugin/sdk.hpp"
#include "openocean/wire/stable_abi.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <string_view>
#include <vector>

namespace {

namespace fs = std::filesystem;
using Json = nlohmann::json;

struct ValidateOptions {
    fs::path package_root;
    fs::path json_output;
};

void print_usage(std::ostream& out) {
    out << "Usage:\n"
        << "  openocean_apkg_validator validate <package.apkg> [--json <result.json>]\n";
}

bool parse_args(int argc,
                const char* const* argv,
                ValidateOptions& options,
                std::string& error) {
    if (argc < 3) {
        error = "validate requires <package.apkg>";
        return false;
    }
    options.package_root = argv[2];
    for (int i = 3; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--json") {
            if (i + 1 >= argc) {
                error = "--json requires a value";
                return false;
            }
            options.json_output = argv[++i];
            continue;
        }
        error = "unknown argument: " + arg;
        return false;
    }
    if (options.package_root.empty()) {
        error = "package path must not be empty";
        return false;
    }
    return true;
}

Json status_json(const openocean::Status& status) {
    return Json{
        {"code", std::string(openocean::to_string(status.code()))},
        {"message", status.message()},
        {"field_path", status.field_path()},
        {"suggestion", status.suggestion()},
    };
}

std::string rel_string(const fs::path& path) {
    return path.generic_string();
}

bool has_file(const openocean::plugin::ApkgPackage& package,
              std::string_view relative_path) {
    return std::any_of(package.files.begin(),
                       package.files.end(),
                       [&](const openocean::plugin::GeneratedFile& file) {
                           return rel_string(file.relative_path) == relative_path;
                       });
}

bool has_path_with_prefix_suffix(const openocean::plugin::ApkgPackage& package,
                                 std::string_view prefix,
                                 std::string_view suffix) {
    return std::any_of(package.files.begin(),
                       package.files.end(),
                       [&](const openocean::plugin::GeneratedFile& file) {
                           const auto rel = rel_string(file.relative_path);
                           return rel.rfind(prefix, 0) == 0 &&
                                  rel.size() >= suffix.size() &&
                                  rel.compare(rel.size() - suffix.size(),
                                              suffix.size(),
                                              suffix) == 0;
                       });
}

const openocean::plugin::GeneratedFile* find_file(
    const openocean::plugin::ApkgPackage& package,
    std::string_view relative_path) {
    const auto it = std::find_if(package.files.begin(),
                                 package.files.end(),
                                 [&](const openocean::plugin::GeneratedFile& file) {
                                     return rel_string(file.relative_path) == relative_path;
                                 });
    return it == package.files.end() ? nullptr : &*it;
}

Json parse_packaged_json(const openocean::plugin::ApkgPackage& package,
                         std::string_view relative_path) {
    const auto* file = find_file(package, relative_path);
    if (file == nullptr) return Json{};
    auto parsed = Json::parse(file->content, nullptr, false);
    return parsed.is_discarded() ? Json{} : parsed;
}

void add_check(Json& checks,
               std::string name,
               bool passed,
               std::string detail = {}) {
    checks.push_back(Json{{"name", std::move(name)},
                          {"passed", passed},
                          {"detail", std::move(detail)}});
}

bool all_checks_passed(const Json& checks) {
    for (const auto& check : checks) {
        if (!check.value("passed", false)) return false;
    }
    return true;
}

Json validation_report(const openocean::plugin::ApkgPackage& package) {
    const auto package_json = parse_packaged_json(package, "package.json");
    const auto has_package_json = package_json.is_object();
    const auto has_manifest = has_file(package, "manifest.json");
    const auto has_digests = has_file(package, "digests.json");
    const auto has_schema =
        has_path_with_prefix_suffix(package, "schemas/", ".json");
    const auto has_interface =
        has_path_with_prefix_suffix(package, "interfaces/", ".json");
    const auto has_editor_json =
        has_path_with_prefix_suffix(package, "editor/payloads/", ".json");
    const auto has_editor_yaml =
        has_path_with_prefix_suffix(package, "editor/payloads/", ".yaml");
    const auto has_sample_graph = has_file(package, "samples/graph.json");
    const auto has_sample_input = has_file(package, "samples/input.json");
    const auto has_test_payload = has_file(package, "samples/test_payload.json");
    const auto has_process_stub =
        has_path_with_prefix_suffix(package, "stubs/process/", ".json");
    const auto has_command_stub =
        has_path_with_prefix_suffix(package, "stubs/command/", ".json");
    const auto has_runtime_binary =
        std::any_of(package.files.begin(),
                    package.files.end(),
                    [](const openocean::plugin::GeneratedFile& file) {
                        return rel_string(file.relative_path).rfind("runtime/", 0) == 0;
                    });
    const auto has_sdk_log_readme = has_file(package, "logs/README.md");
    const auto has_sdk_log_example = has_file(package, "logs/openocean_sdk.log.example");

    const auto stable_abi_version =
        package_json.value("stable_abi_version", std::string{});
    const auto payload_encoding =
        package_json.value("payload_encoding", std::string{});
    const auto interfaces =
        package_json.contains("interfaces") && package_json["interfaces"].is_array()
            ? package_json["interfaces"].size()
            : std::size_t{0};

    Json checks = Json::array();
    add_check(checks, "package_json", has_package_json);
    add_check(checks, "manifest_json", has_manifest);
    add_check(checks, "digests_json", has_digests);
    add_check(checks,
              "stable_abi",
              stable_abi_version == openocean::wire::kStableAbiVersion,
              stable_abi_version);
    add_check(checks,
              "payload_encoding",
              payload_encoding == openocean::wire::kStablePayloadEncoding,
              payload_encoding);
    add_check(checks, "schema_json", has_schema);
    add_check(checks, "interface_json", has_interface);
    add_check(checks, "editor_json", has_editor_json);
    add_check(checks, "editor_yaml", has_editor_yaml);
    add_check(checks, "sample_graph", has_sample_graph);
    add_check(checks, "sample_input", has_sample_input);
    add_check(checks, "test_payload", has_test_payload);
    add_check(checks,
              "runtime_stub",
              has_process_stub || has_command_stub,
              has_process_stub ? "process" : (has_command_stub ? "command" : ""));
    add_check(checks,
              "runtime_binary_for_process_worker",
              !has_process_stub || has_runtime_binary,
              has_process_stub ? "process worker package" : "not required");
    add_check(checks,
              "sdk_log",
              !package_json.value("sdk_log", Json::object()).value("enabled", false) ||
                  (has_sdk_log_readme && has_sdk_log_example),
              has_sdk_log_readme && has_sdk_log_example ? "developer log files present" : "");

    Json facts = Json::object();
    facts["stable_abi_version"] = stable_abi_version;
    facts["payload_encoding"] = payload_encoding;
    facts["interface_count"] = interfaces;
    facts["has_process_stub"] = has_process_stub;
    facts["has_command_stub"] = has_command_stub;
    facts["has_runtime_binary"] = has_runtime_binary;
    facts["has_editor_yaml"] = has_editor_yaml;
    facts["has_test_payload"] = has_test_payload;
    facts["has_sdk_log"] = has_sdk_log_readme && has_sdk_log_example;

    Json report = Json::object();
    report["ok"] = all_checks_passed(checks);
    report["tool"] = "openocean_apkg_validator";
    report["package_root"] = package.package_root.string();
    report["plugin_id"] = package.manifest.plugin_id;
    report["plugin_version"] = package.manifest.version;
    report["abi_version"] = package.manifest.abi_version;
    report["node_count"] = package.manifest.nodes.size();
    report["file_count"] = package.files.size();
    report["package_digest"] = package.package_digest;
    report["facts"] = std::move(facts);
    report["checks"] = std::move(checks);
    return report;
}

bool write_json_file(const fs::path& path, const Json& json, std::string& error) {
    std::error_code ec;
    if (path.has_parent_path()) {
        fs::create_directories(path.parent_path(), ec);
        if (ec) {
            error = "failed to create output directory: " + ec.message();
            return false;
        }
    }
    std::ofstream file(path, std::ios::binary);
    if (!file.is_open()) {
        error = "failed to open output json file";
        return false;
    }
    file << json.dump(2) << "\n";
    return true;
}

int validate_package(const ValidateOptions& options) {
    auto inspected = openocean::plugin::inspect_apkg_package(options.package_root);
    Json report;
    if (inspected.is_error()) {
        report = Json{{"ok", false},
                      {"tool", "openocean_apkg_validator"},
                      {"package_root", options.package_root.string()},
                      {"status", status_json(inspected.status())}};
    } else {
        report = validation_report(inspected.value());
    }

    if (!options.json_output.empty()) {
        std::string error;
        if (!write_json_file(options.json_output, report, error)) {
            std::cerr << error << "\n";
            return 2;
        }
    }

    std::cout << report.dump(2) << "\n";
    return report.value("ok", false) ? 0 : 1;
}

}  // namespace

int main(int argc, const char* const* argv) {
    if (argc < 2) {
        print_usage(std::cerr);
        return 2;
    }
    const std::string command = argv[1];
    if (command == "--help" || command == "-h") {
        print_usage(std::cout);
        return 0;
    }
    if (command != "validate") {
        std::cerr << "unknown command: " << command << "\n";
        print_usage(std::cerr);
        return 2;
    }

    ValidateOptions options;
    std::string error;
    if (!parse_args(argc, argv, options, error)) {
        std::cerr << error << "\n";
        print_usage(std::cerr);
        return 2;
    }
    return validate_package(options);
}
