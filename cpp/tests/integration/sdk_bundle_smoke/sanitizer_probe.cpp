#include <openocean/hashing/hash_builder.hpp>

#include <limits>
#include <string_view>

int main(int argc, char** argv) {
    openocean::hashing::HashBuilder hash;
    hash.update("sanitized external SDK consumer");
    const auto digest = hash.finalize();
    if (digest.to_hex().empty()) return 2;
    if (argc < 2) return 0;
    if (std::string_view(argv[1]) == "address") {
        int values[1] = {0};
        volatile int index = argc - 1;
        return values[index];
    }
    if (std::string_view(argv[1]) == "undefined") {
        volatile int maximum = std::numeric_limits<int>::max();
        return maximum + argc;
    }
    return 3;
}
