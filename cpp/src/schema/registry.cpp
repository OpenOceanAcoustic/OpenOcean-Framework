#include "openocean/schema/registry.hpp"

namespace openocean {
namespace schema {

ValidationResult SchemaRegistry::register_schema(Schema schema) {
    auto validation = validator_.validate_schema(schema);
    if (!validation.ok()) return validation;

    auto name = schema.name;
    if (schemas_.find(name) != schemas_.end()) {
        validation.add_error("OO-SCHEMA-REGISTRY-001", "schema already registered: " + name, "name",
                             "Use a unique schema name or clear the registry.");
        return validation;
    }

    schemas_.emplace(std::move(name), std::move(schema));
    return validation;
}

const Schema* SchemaRegistry::find(std::string_view name) const noexcept {
    auto it = schemas_.find(std::string(name));
    return it == schemas_.end() ? nullptr : &it->second;
}

}  // namespace schema
}  // namespace openocean
