#pragma once
#include "openocean/cache/fingerprint.hpp"

namespace openocean::compiler {
struct ExecutionPlan;
struct LanguageProgram;
}  // namespace openocean::compiler
namespace openocean::cache {
/// Versioned semantic identity for an immutable compiled execution plan.
[[nodiscard]] Result<Fingerprint> fingerprint_execution_plan(const compiler::ExecutionPlan& plan);
}  // namespace openocean::cache

namespace openocean::identity {
// Normalizes definition tables while retaining semantically ordered control/parameter lists.
[[nodiscard]] Result<hashing::Digest> fingerprint_language_program(
    const compiler::LanguageProgram& program);
}  // namespace openocean::identity
