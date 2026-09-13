#include <exception>
#include <iostream>

#include "openocean/cli/cli.hpp"

int main(int argc, const char** argv) try {
    return openocean::cli::run(argc, argv);
} catch (const std::exception& error) {
    std::cerr << "OpenOcean command failed: " << error.what() << '\n';
    return 1;
} catch (...) {
    std::cerr << "OpenOcean command failed with an unknown exception\n";
    return 1;
}
