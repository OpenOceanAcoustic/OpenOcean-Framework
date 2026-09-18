#pragma once
/// @file graph.hpp
/// @brief Blueprint graph user-expression contract.

#include <cstdint>
#include <map>
#include <nlohmann/json_fwd.hpp>
#include <string>
#include <string_view>
#include <vector>

#include "edge.hpp"
#include "node.hpp"
#include "openocean/base/result.hpp"
#include "openocean/diagnostics/diagnostic.hpp"

namespace openocean {
namespace blueprint {

enum class GraphExecutionModel : std::uint8_t {
    kDataflow = 0,
    kHybridToken,
};

[[nodiscard]] std::string_view to_string(GraphExecutionModel model) noexcept;
[[nodiscard]] GraphExecutionModel graph_execution_model_from_string(std::string_view text) noexcept;

enum class UnhandledFailurePolicy : std::uint8_t {
    kGraphFailed = 0,
};

[[nodiscard]] std::string_view to_string(UnhandledFailurePolicy policy) noexcept;
[[nodiscard]] UnhandledFailurePolicy unhandled_failure_policy_from_string(
    std::string_view text) noexcept;

struct GraphControlPolicy {
    std::uint32_t version = 1;
    UnhandledFailurePolicy unhandled_failure = UnhandledFailurePolicy::kGraphFailed;

    [[nodiscard]] bool operator==(const GraphControlPolicy&) const = default;
};

struct GraphMetadata {
    std::string name;
    std::uint32_t version = 1;
    std::string description;
    std::map<std::string, std::string> ui;

    [[nodiscard]] bool operator==(const GraphMetadata& rhs) const noexcept;
    [[nodiscard]] bool operator!=(const GraphMetadata& rhs) const noexcept {
        return !(*this == rhs);
    }
};

struct SubGraph {
    std::string id;
    std::string display_name;
    std::vector<std::string> node_ids;
    std::vector<std::string> edge_ids;
    std::string comment;

    [[nodiscard]] bool operator==(const SubGraph& rhs) const noexcept;
    [[nodiscard]] bool operator!=(const SubGraph& rhs) const noexcept { return !(*this == rhs); }
};

struct GraphValidationResult {
    std::vector<diagnostics::Diagnostic> diagnostics;

    [[nodiscard]] bool ok() const noexcept;
    void add_error(std::string code, std::string message, std::string node_id = {},
                   std::string pin_id = {}, std::string field_path = {},
                   std::string suggestion = {});
};

class Graph {
public:
    std::string id;
    GraphExecutionModel execution_model = GraphExecutionModel::kDataflow;
    GraphControlPolicy control_policy;
    GraphMetadata metadata;
    std::vector<Node> nodes;
    std::vector<Edge> edges;
    std::vector<SubGraph> subgraphs;

    [[nodiscard]] const Node* find_node(std::string_view node_id) const noexcept;
    [[nodiscard]] Node* find_node(std::string_view node_id) noexcept;
    [[nodiscard]] const Edge* find_edge(std::string_view edge_id) const noexcept;
    [[nodiscard]] const Pin* find_pin(std::string_view node_id,
                                      std::string_view pin_id) const noexcept;
    [[nodiscard]] Pin* find_pin(std::string_view node_id, std::string_view pin_id) noexcept;

    [[nodiscard]] bool add_node(Node node);
    [[nodiscard]] bool remove_node(std::string_view node_id);
    [[nodiscard]] bool add_edge(Edge edge);
    [[nodiscard]] bool remove_edge(std::string_view edge_id);

    [[nodiscard]] GraphValidationResult validate() const;
    [[nodiscard]] bool operator==(const Graph& rhs) const noexcept;
    [[nodiscard]] bool operator!=(const Graph& rhs) const noexcept { return !(*this == rhs); }

    [[nodiscard]] std::string to_json() const;
    [[nodiscard]] nlohmann::json to_json_value() const;
    [[nodiscard]] static Result<Graph> from_json_value(const nlohmann::json& value);
    [[nodiscard]] static Graph from_json(std::string_view json_text);
};

void to_json(nlohmann::json& j, const GraphMetadata& metadata);
void from_json(const nlohmann::json& j, GraphMetadata& metadata);
void to_json(nlohmann::json& j, const GraphControlPolicy& policy);
void from_json(const nlohmann::json& j, GraphControlPolicy& policy);
void to_json(nlohmann::json& j, const SubGraph& subgraph);
void from_json(const nlohmann::json& j, SubGraph& subgraph);
void to_json(nlohmann::json& j, const Graph& graph);
void from_json(const nlohmann::json& j, Graph& graph);

}  // namespace blueprint
}  // namespace openocean
