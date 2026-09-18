#include "host_internal.hpp"

namespace openocean::app_host {

void print_usage(std::ostream& out) {
    out << "Usage:\n"
        << "  openocean_app_host --help\n"
        << "  openocean_app_host contract --json\n"
        << "  openocean_app_host probe --workspace <dir> --plugin-store <dir>\n"
        << "  openocean_app_host scenario <scenario.json> --workspace <dir> "
           "[--plugin-store <dir>] --out <result.json>\n"
        << "  openocean_app_host interactive --workspace <dir> --plugin-store <dir>\n";
}

bool parse_probe_args(int argc, const char* const* argv, ProbeOptions& options,
                      std::string& error) {
    for (int i = 2; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--workspace") {
            if (i + 1 >= argc) {
                error = "--workspace requires a value";
                return false;
            }
            options.workspace_root = argv[++i];
        } else if (arg == "--plugin-store") {
            if (i + 1 >= argc) {
                error = "--plugin-store requires a value";
                return false;
            }
            options.plugin_store_root = argv[++i];
        } else {
            error = "unknown argument: " + arg;
            return false;
        }
    }
    if (options.workspace_root.empty() || options.plugin_store_root.empty()) {
        error = "probe requires --workspace and --plugin-store";
        return false;
    }
    return true;
}

bool parse_scenario_args(int argc, const char* const* argv, ScenarioOptions& options,
                         std::string& error) {
    if (argc < 3) {
        error = "scenario requires <scenario.json>";
        return false;
    }
    options.scenario_path = argv[2];
    for (int i = 3; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--workspace") {
            if (i + 1 >= argc) {
                error = "--workspace requires a value";
                return false;
            }
            options.workspace_root = argv[++i];
        } else if (arg == "--plugin-store") {
            if (i + 1 >= argc) {
                error = "--plugin-store requires a value";
                return false;
            }
            options.plugin_store_root = argv[++i];
        } else if (arg == "--out") {
            if (i + 1 >= argc) {
                error = "--out requires a value";
                return false;
            }
            options.output_path = argv[++i];
        } else {
            error = "unknown argument: " + arg;
            return false;
        }
    }
    if (options.workspace_root.empty() || options.output_path.empty()) {
        error = "scenario requires --workspace and --out";
        return false;
    }
    return true;
}

bool parse_interactive_args(int argc, const char* const* argv, InteractiveOptions& options,
                            std::string& error) {
    for (int i = 2; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--workspace") {
            if (i + 1 >= argc) {
                error = "--workspace requires a value";
                return false;
            }
            options.workspace_root = argv[++i];
        } else if (arg == "--plugin-store") {
            if (i + 1 >= argc) {
                error = "--plugin-store requires a value";
                return false;
            }
            options.plugin_store_root = argv[++i];
        } else {
            error = "unknown argument: " + arg;
            return false;
        }
    }
    if (options.workspace_root.empty() || options.plugin_store_root.empty()) {
        error = "interactive requires --workspace and --plugin-store";
        return false;
    }
    return true;
}

}  // namespace openocean::app_host
