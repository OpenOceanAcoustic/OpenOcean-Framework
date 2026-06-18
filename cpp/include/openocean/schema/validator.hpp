#pragma once
/// @file validator.hpp
/// @brief Schema validation with field-path diagnostics.

#include "schema.hpp"
#include "openocean/diagnostics/diagnostic.hpp"

#include <string_view>
#include <vector>

namespace openocean {
namespace schema {

struct ValidationResult {
    std::vector<diagnostics::Diagnostic> diagnostics;

    [[nodiscard]] bool ok() const noexcept;
    [[nodiscard]] bool has_errors() const noexcept { return !ok(); }
    void add_error(std::string code,
                   std::string message,
                   std::string field_path,
                   std::string suggestion = {});
};

class SchemaValidator {
public:
    [[nodiscard]] ValidationResult validate_schema(const Schema& schema) const;
    [[nodiscard]] ValidationResult validate_json(const Schema& schema,
                                                 std::string_view json_text) const;
};

}  // namespace schema
}  // namespace openocean
