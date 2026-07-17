#include "openocean/io/path_encoding.hpp"
#include "openocean/plugin/sdk.hpp"
#include "openocean/version.hpp"

#include <filesystem>
#include <iostream>
#include <string>

namespace {

void print_usage(std::ostream& out) {
    out << "Usage:\n"
        << "  openocean_plugin_installer install <package.apkg> --store <plugin-store>\n"
        << "  openocean_plugin_installer ensure <package.apkg> --store <plugin-store>\n";
}

struct InstallOptions {
    std::filesystem::path package_root;
    std::filesystem::path store_root;
};

template <typename Char>
[[nodiscard]] bool ascii_equals(std::basic_string_view<Char> value,
                                std::string_view expected) {
    if (value.size() != expected.size()) return false;
    for (std::size_t index = 0; index < value.size(); ++index) {
        if (value[index] != static_cast<Char>(expected[index])) return false;
    }
    return true;
}

template <typename Char>
[[nodiscard]] std::string ascii_argument(std::basic_string_view<Char> value) {
    std::string result;
    result.reserve(value.size());
    for (const auto ch : value) {
        if (ch < 0 || static_cast<unsigned long long>(ch) > 0x7fULL) return {};
        result.push_back(static_cast<char>(ch));
    }
    return result;
}

template <typename Char>
bool parse_install_args(int argc,
                        Char* const* argv,
                        InstallOptions& options,
                        std::string& error) {
    if (argc < 5) {
        error = "install requires <package.apkg> and --store <plugin-store>";
        return false;
    }
    options.package_root = argv[2];
    for (int i = 3; i < argc; ++i) {
        const std::basic_string_view<Char> arg = argv[i];
        if (ascii_equals(arg, "--store")) {
            if (i + 1 >= argc) {
                error = "--store requires a value";
                return false;
            }
            options.store_root = argv[++i];
            continue;
        }
        const auto printable = ascii_argument(arg);
        error = printable.empty() ? "unknown non-ASCII argument"
                                  : "unknown argument: " + printable;
        return false;
    }
    if (options.package_root.empty()) {
        error = "package path must not be empty";
        return false;
    }
    if (options.store_root.empty()) {
        error = "plugin store path must not be empty";
        return false;
    }
    return true;
}

int install_package(const InstallOptions& parsed,
                    openocean::plugin::PluginInstallMode mode) {
    openocean::plugin::PluginInstallOptions options;
    options.plugin_store_root = parsed.store_root;
    options.mode = mode;

    auto installed =
        openocean::plugin::install_apkg_package(parsed.package_root, options);
    if (installed.is_error()) {
        const auto& status = installed.status();
        std::cerr << "install failed: " << status.message();
        if (!status.field_path().empty()) {
            std::cerr << " [" << status.field_path() << "]";
        }
        if (!status.suggestion().empty()) {
            std::cerr << "\n" << status.suggestion();
        }
        std::cerr << "\n";
        return 2;
    }

    const auto& value = installed.value();
    std::cout << (value.already_installed ? "already installed " : "installed ")
              << value.manifest.plugin_id << "@"
              << value.manifest.version << "\n"
              << "root=" << openocean::io::path_to_utf8(value.install_root) << "\n"
              << "digest=" << value.package_digest << "\n";
    if (value.generation != 0) {
        std::cout << "generation=" << value.generation << "\n";
    }
    return 0;
}

template <typename Char>
int run_installer(int argc, Char* const* argv) {
    if (argc < 2) {
        print_usage(std::cerr);
        return 1;
    }

    const auto command = ascii_argument(std::basic_string_view<Char>(argv[1]));
    if (command.empty()) {
        std::cerr << "command must be ASCII\n";
        print_usage(std::cerr);
        return 1;
    }
    if (command == "--version") {
        std::cout << openocean::product_version_banner("openocean_plugin_installer") << '\n';
        return 0;
    }
    if (command == "--help" || command == "-h") {
        print_usage(std::cout);
        return 0;
    }
    if (command != "install" && command != "ensure") {
        std::cerr << "unknown command: " << command << "\n";
        print_usage(std::cerr);
        return 1;
    }

    InstallOptions options;
    std::string error;
    if (!parse_install_args(argc, argv, options, error)) {
        std::cerr << error << "\n";
        print_usage(std::cerr);
        return 1;
    }
    return install_package(
        options,
        command == "ensure"
            ? openocean::plugin::PluginInstallMode::kEnsureExisting
            : openocean::plugin::PluginInstallMode::kRejectExisting);
}

}  // namespace

#ifdef _WIN32
int wmain(int argc, wchar_t* argv[]) {
    return run_installer(argc, argv);
}
#else
int main(int argc, char* argv[]) {
    return run_installer(argc, argv);
}
#endif
