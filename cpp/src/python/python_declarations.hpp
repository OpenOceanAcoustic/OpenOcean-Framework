#pragma once
#include "openocean/python/python_worker.hpp"
namespace openocean::python::detail {
[[nodiscard]] schema::Field python_field(std::string name, schema::FieldType type, bool required,
                                         std::string description);
[[nodiscard]] plugin::NodeManifest python_node_manifest();
[[nodiscard]] types::PinType python_pin_type();
}  // namespace openocean::python::detail
