#include "host_internal.hpp"

using namespace openocean::app_host;

int main(int argc, const char* const* argv) try {
    if (argc < 2) {
        print_usage(std::cerr);
        return 1;
    }

    const std::string command = argv[1];
    if (command == "--version") {
        std::cout << openocean::product_version_banner("openocean_app_host") << '\n';
        return 0;
    }
    if (command == "--help" || command == "-h") {
        print_usage(std::cout);
        return 0;
    }

    if (command == "contract") {
        if (argc != 3 || std::string_view(argv[2]) != "--json") {
            std::cerr << "contract requires --json\n";
            print_usage(std::cerr);
            return 1;
        }
        std::cout << control_contract_json().dump(2) << '\n';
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
        return probe(options);
    }

    if (command == "scenario") {
        ScenarioOptions options;
        std::string error;
        if (!parse_scenario_args(argc, argv, options, error)) {
            std::cerr << error << "\n";
            print_usage(std::cerr);
            return 1;
        }
        return run_scenario(options);
    }

    if (command == "interactive") {
        InteractiveOptions options;
        std::string error;
        if (!parse_interactive_args(argc, argv, options, error)) {
            std::cerr << error << "\n";
            print_usage(std::cerr);
            return 1;
        }
        return run_interactive(options);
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
