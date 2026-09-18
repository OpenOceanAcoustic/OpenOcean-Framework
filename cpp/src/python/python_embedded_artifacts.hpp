#pragma once
#include "openocean/python/python_worker.hpp"
namespace openocean::python::detail {
// Verify embedded Artifact descriptors before publishing a JSON contract value.
Result<bool> validate_embedded_artifacts(const DataPayload& payload, const PythonWorkerSpec& spec,
                                         std::size_t max_bytes);
}  // namespace openocean::python::detail
