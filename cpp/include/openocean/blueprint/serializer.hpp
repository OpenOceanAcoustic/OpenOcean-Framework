#pragma once
/// @file serializer.hpp
/// @brief Blueprint graph JSON serialization facade.

#include <string>
#include <string_view>

#include "graph.hpp"

namespace openocean {
namespace blueprint {

class GraphSerializer {
public:
    [[nodiscard]] static std::string to_json(const Graph& graph);
    [[nodiscard]] static Graph from_json(std::string_view json_text);
};

}  // namespace blueprint
}  // namespace openocean
