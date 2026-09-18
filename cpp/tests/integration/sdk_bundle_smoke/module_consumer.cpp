#include <openocean/hashing/hash_builder.hpp>
#include <openocean/io/yaml.hpp>

int main() {
    openocean::hashing::HashBuilder whole;
    whole.update("portable SDK");
    openocean::hashing::HashBuilder parts;
    parts.update("portable ");
    parts.update("SDK");
    if (whole.finalize() != parts.finalize()) return 1;
    const auto yaml = openocean::io::json_to_yaml(nlohmann::json{{"answer", 42}});
    return yaml.ok() ? 0 : 2;
}
