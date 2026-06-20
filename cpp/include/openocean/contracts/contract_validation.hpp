#pragma once

#include "openocean/diagnostics/diagnostic.hpp"

#include <string>
#include <vector>

namespace openocean::contracts {

struct ContractValidationResult {
    std::vector<diagnostics::Diagnostic> diagnostics;

    [[nodiscard]] bool ok() const noexcept { return diagnostics.empty(); }

    void add_error(std::string code,
                   std::string message,
                   std::string field_path = {},
                   std::string suggestion = {}) {
        auto diagnostic = diagnostics::Diagnostic::error(std::move(code), std::move(message));
        diagnostic.field_path = std::move(field_path);
        diagnostic.suggestion = std::move(suggestion);
        diagnostics.push_back(std::move(diagnostic));
    }

    void merge(const ContractValidationResult& other) {
        diagnostics.insert(diagnostics.end(), other.diagnostics.begin(), other.diagnostics.end());
    }
};

}  // namespace openocean::contracts
