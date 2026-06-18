#pragma once
/// @file serializer.hpp
/// @brief Blueprint graph JSON serialization facade.

#include "graph.hpp"

#include <string>
#include <string_view>

namespace openocean {
namespace blueprint {

class GraphSerializer {
public:
    [[nodiscard]] static std::string to_json(const Graph& graph);
    [[nodiscard]] static Graph from_json(std::string_view json_text) noexcept;
};

}  // namespace blueprint
}  // namespace openocean
