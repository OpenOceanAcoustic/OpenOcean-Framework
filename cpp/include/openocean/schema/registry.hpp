#pragma once
/// @file registry.hpp
/// @brief In-memory SchemaRegistry for M02 declaration contracts.

#include "schema.hpp"
#include "validator.hpp"

#include <string>
#include <string_view>
#include <unordered_map>

namespace openocean {
namespace schema {

class SchemaRegistry {
public:
    [[nodiscard]] ValidationResult register_schema(Schema schema);
    [[nodiscard]] const Schema* find(std::string_view name) const noexcept;
    [[nodiscard]] std::size_t size() const noexcept { return schemas_.size(); }
    [[nodiscard]] bool empty() const noexcept { return schemas_.empty(); }
    void clear() noexcept { schemas_.clear(); }

private:
    std::unordered_map<std::string, Schema> schemas_;
    SchemaValidator validator_;
};

}  // namespace schema
}  // namespace openocean
