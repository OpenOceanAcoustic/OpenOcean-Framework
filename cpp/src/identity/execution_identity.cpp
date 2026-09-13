#include "openocean/identity/execution_identity.hpp"

#include <algorithm>
#include <nlohmann/json.hpp>

#include "openocean/cache/fingerprint.hpp"
#include "openocean/compiler/execution_plan.hpp"

namespace openocean::cache {
namespace {
Status invalid_fingerprint_input(std::string message, std::string field, std::string hint) {
    return Status::Error(ErrorCode::kInvalidArgument, std::move(message), "cache.fingerprint", {},
                         {}, std::move(field), std::move(hint));
}
}  // namespace

namespace {

Status require_text(std::string_view value, std::string field_path, std::string message) {
    if (!value.empty()) return Status::Ok();
    return invalid_fingerprint_input(
        std::move(message), std::move(field_path),
        "Regenerate the ExecutionPlan from validated Blueprint and plugin contracts.");
}

void feed_pin(FingerprintBuilder& builder, const std::string& prefix,
              const compiler::PlanPinContract& pin) {
    builder.feed_param(prefix + ".pin_id", pin.pin_id);
    if (!pin.contract_schema_json.empty())
        builder.feed_param(prefix + ".contract_schema_json", pin.contract_schema_json);
    builder.feed_param(prefix + ".kind", std::string(blueprint::to_string(pin.kind)));
    builder.feed_param(prefix + ".schema_id", pin.schema_id);
    builder.feed_param(prefix + ".contract_version",
                       static_cast<std::int64_t>(pin.contract_version));
    builder.feed_param(prefix + ".type_id", pin.type_id);
    builder.feed_param(prefix + ".adapter_id", pin.adapter_id);
    builder.feed_param(prefix + ".dataset_mapping_id", pin.dataset_mapping_id);
}

void feed_field_binding(FingerprintBuilder& builder, const std::string& prefix,
                        const contracts::FieldBinding& binding) {
    builder.feed_param(prefix + ".target_field", binding.target_field);
    builder.feed_param(prefix + ".source.type",
                       std::string(contracts::to_string(binding.source.type)));
    builder.feed_param(prefix + ".source.node_id", binding.source.node_id);
    builder.feed_param(prefix + ".source.field_path", binding.source.field_path);
    builder.feed_param(prefix + ".source.value", binding.source.value);
    builder.feed_param(prefix + ".source.parameter_name", binding.source.parameter_name);
    builder.feed_param(prefix + ".mapping.count",
                       static_cast<std::int64_t>(binding.mapping.operations.size()));
    for (std::size_t i = 0; i < binding.mapping.operations.size(); ++i) {
        const auto& op = binding.mapping.operations[i];
        const auto op_prefix = prefix + ".mapping." + std::to_string(i);
        builder.feed_param(op_prefix + ".kind", std::string(contracts::to_string(op.kind)));
        builder.feed_param(op_prefix + ".argument", op.argument);
    }
}

void feed_connection(FingerprintBuilder& builder, const std::string& prefix,
                     const compiler::PlanConnectionContract& connection) {
    builder.feed_param(prefix + ".resolution",
                       std::string(compiler::to_string(connection.resolution)));
    builder.feed_param(prefix + ".upstream_schema_id", connection.upstream_schema_id);
    builder.feed_param(prefix + ".upstream_schema_version", connection.upstream_schema_version);
    builder.feed_param(prefix + ".downstream_schema_id", connection.downstream_schema_id);
    builder.feed_param(prefix + ".downstream_schema_version", connection.downstream_schema_version);
    builder.feed_param(prefix + ".adapter_id", connection.adapter_id);
    builder.feed_param(prefix + ".adapter_version", connection.adapter_version);
    builder.feed_param(prefix + ".adapter_lossy", connection.adapter_lossy ? "true" : "false");
    builder.feed_param(prefix + ".adapter_requires_confirmation",
                       connection.adapter_requires_confirmation ? "true" : "false");
    builder.feed_param(prefix + ".field_binding_count",
                       static_cast<std::int64_t>(connection.field_bindings.size()));
    for (std::size_t i = 0; i < connection.field_bindings.size(); ++i) {
        feed_field_binding(builder, prefix + ".field_bindings." + std::to_string(i),
                           connection.field_bindings[i]);
    }
}

Status validate_pin(const compiler::PlanPinContract& pin, const std::string& prefix) {
    auto status = require_text(pin.pin_id, prefix + ".pin_id", "plan pin id is empty");
    if (!status.ok()) return status;
    if (pin.kind != blueprint::PinKind::kData) return Status::Ok();
    status = require_text(pin.schema_id, prefix + ".schema_id", "plan pin schema id is empty");
    if (!status.ok()) return status;
    status = require_text(pin.type_id, prefix + ".type_id", "plan pin type id is empty");
    if (!status.ok()) return status;
    if (pin.contract_version == 0) {
        return invalid_fingerprint_input("plan pin contract version must be positive",
                                         prefix + ".contract_version",
                                         "Use a positive schema contract version.");
    }
    return Status::Ok();
}

}  // namespace

Result<Fingerprint> fingerprint_execution_plan(const compiler::ExecutionPlan& plan) {
    auto status = require_text(plan.id, "plan.id", "execution plan id is empty");
    if (!status.ok()) return Result<Fingerprint>::Error(std::move(status));
    status = require_text(plan.graph_id, "plan.graph_id", "execution plan graph id is empty");
    if (!status.ok()) return Result<Fingerprint>::Error(std::move(status));
    if (plan.nodes.empty()) {
        return Result<Fingerprint>::Error(invalid_fingerprint_input(
            "execution plan must contain nodes", "plan.nodes",
            "Compile a non-empty Blueprint Graph before creating cache fingerprints."));
    }
    if (plan.topological_order.empty()) {
        return Result<Fingerprint>::Error(invalid_fingerprint_input(
            "execution plan topological order is empty", "plan.topological_order",
            "Regenerate the ExecutionPlan from GraphCompiler."));
    }

    FingerprintBuilder builder;
    builder.feed_param("plan.id", plan.id);
    builder.feed_param("plan.graph_id", plan.graph_id);
    builder.feed_param("plan.version", static_cast<std::int64_t>(plan.version));
    builder.feed_param("plan.blueprint_digest", plan.blueprint_digest);
    builder.feed_param("plan.execution_model",
                       std::string(blueprint::to_string(plan.execution_model)));
    builder.feed_param("plan.context_schema_version",
                       static_cast<std::int64_t>(plan.context_schema_version));
    status = builder.feed_json("plan.control_policy", nlohmann::json(plan.control_policy));
    if (!status.ok()) return Result<Fingerprint>::Error(std::move(status));
    status = builder.feed_json("plan.simulation", nlohmann::json(plan.simulation));
    if (!status.ok()) return Result<Fingerprint>::Error(std::move(status));
    status = builder.feed_json("plan.language", nlohmann::json(plan.language));
    if (!status.ok()) return Result<Fingerprint>::Error(std::move(status));
    status = builder.feed_json("plan.control_flow", nlohmann::json(plan.control_flow));
    if (!status.ok()) return Result<Fingerprint>::Error(std::move(status));

    auto nodes = plan.nodes;
    std::sort(nodes.begin(), nodes.end(),
              [](const auto& lhs, const auto& rhs) { return lhs.node_id < rhs.node_id; });
    for (auto& node : nodes) {
        const auto node_prefix = "nodes." + node.node_id;
        status = require_text(node.node_id, node_prefix + ".node_id", "plan node id is empty");
        if (!status.ok()) return Result<Fingerprint>::Error(std::move(status));
        status = require_text(node.manifest_node_id, node_prefix + ".manifest_node_id",
                              "plan node manifest id is empty");
        if (!status.ok()) return Result<Fingerprint>::Error(std::move(status));
        status = require_text(node.plugin_id, node_prefix + ".plugin_id",
                              "plan node plugin id is empty");
        if (!status.ok()) return Result<Fingerprint>::Error(std::move(status));
        if (node.contract_version == 0) {
            return Result<Fingerprint>::Error(invalid_fingerprint_input(
                "plan node contract version must be positive", node_prefix + ".contract_version",
                "Use a positive node contract version."));
        }

        builder.feed_param(node_prefix + ".manifest_node_id", node.manifest_node_id);
        builder.feed_param(node_prefix + ".plugin_id", node.plugin_id);
        builder.feed_param(node_prefix + ".plugin_version", node.plugin_version);
        builder.feed_param(node_prefix + ".abi_version", node.abi_version);
        builder.feed_param(node_prefix + ".contract_version",
                           static_cast<std::int64_t>(node.contract_version));
        builder.feed_param(node_prefix + ".adapter_id", node.adapter_id);
        builder.feed_param(node_prefix + ".adapter_version", node.adapter_version);
        builder.feed_param(node_prefix + ".dataset_mapping_id", node.dataset_mapping_id);
        builder.feed_param(node_prefix + ".input_mode", node.input_mode);
        builder.feed_param(node_prefix + ".streaming_mode", node.streaming_mode);
        builder.feed_param(node_prefix + ".configuration_digest", node.configuration_digest);
        builder.feed_param(node_prefix + ".activation_mode",
                           std::string(blueprint::to_string(node.activation_mode)));
        status = builder.feed_json(node_prefix + ".language", nlohmann::json(node.language));
        if (!status.ok()) return Result<Fingerprint>::Error(std::move(status));
        status = builder.feed_json(node_prefix + ".control", nlohmann::json(node.control));
        if (!status.ok()) return Result<Fingerprint>::Error(std::move(status));
        status = builder.feed_json(node_prefix + ".execution", nlohmann::json(node.execution));
        if (!status.ok()) return Result<Fingerprint>::Error(std::move(status));

        std::sort(node.inputs.begin(), node.inputs.end(),
                  [](const auto& lhs, const auto& rhs) { return lhs.pin_id < rhs.pin_id; });
        for (const auto& pin : node.inputs) {
            const auto pin_prefix = node_prefix + ".inputs." + pin.pin_id;
            status = validate_pin(pin, pin_prefix);
            if (!status.ok()) return Result<Fingerprint>::Error(std::move(status));
            feed_pin(builder, pin_prefix, pin);
        }
        std::sort(node.outputs.begin(), node.outputs.end(),
                  [](const auto& lhs, const auto& rhs) { return lhs.pin_id < rhs.pin_id; });
        for (const auto& pin : node.outputs) {
            const auto pin_prefix = node_prefix + ".outputs." + pin.pin_id;
            status = validate_pin(pin, pin_prefix);
            if (!status.ok()) return Result<Fingerprint>::Error(std::move(status));
            feed_pin(builder, pin_prefix, pin);
        }
    }

    auto edges = plan.edges;
    std::sort(edges.begin(), edges.end(),
              [](const auto& lhs, const auto& rhs) { return lhs.edge_id < rhs.edge_id; });
    for (const auto& edge : edges) {
        const auto edge_prefix = "edges." + edge.edge_id;
        status = require_text(edge.edge_id, edge_prefix + ".edge_id", "plan edge id is empty");
        if (!status.ok()) return Result<Fingerprint>::Error(std::move(status));
        status = require_text(edge.from_node_id, edge_prefix + ".from_node_id",
                              "plan edge source node is empty");
        if (!status.ok()) return Result<Fingerprint>::Error(std::move(status));
        status = require_text(edge.from_pin_id, edge_prefix + ".from_pin_id",
                              "plan edge source pin is empty");
        if (!status.ok()) return Result<Fingerprint>::Error(std::move(status));
        status = require_text(edge.to_node_id, edge_prefix + ".to_node_id",
                              "plan edge target node is empty");
        if (!status.ok()) return Result<Fingerprint>::Error(std::move(status));
        status = require_text(edge.to_pin_id, edge_prefix + ".to_pin_id",
                              "plan edge target pin is empty");
        if (!status.ok()) return Result<Fingerprint>::Error(std::move(status));
        if (edge.kind == blueprint::EdgeKind::kData) {
            status = require_text(edge.schema_id, edge_prefix + ".schema_id",
                                  "plan edge schema id is empty");
            if (!status.ok()) return Result<Fingerprint>::Error(std::move(status));
            status = require_text(edge.from_type_id, edge_prefix + ".from_type_id",
                                  "plan edge source type is empty");
            if (!status.ok()) return Result<Fingerprint>::Error(std::move(status));
            status = require_text(edge.to_type_id, edge_prefix + ".to_type_id",
                                  "plan edge target type is empty");
            if (!status.ok()) return Result<Fingerprint>::Error(std::move(status));
        }

        builder.feed_param(edge_prefix + ".from_node_id", edge.from_node_id);
        builder.feed_param(edge_prefix + ".from_pin_id", edge.from_pin_id);
        builder.feed_param(edge_prefix + ".to_node_id", edge.to_node_id);
        builder.feed_param(edge_prefix + ".to_pin_id", edge.to_pin_id);
        builder.feed_param(edge_prefix + ".kind", std::string(blueprint::to_string(edge.kind)));
        builder.feed_param(edge_prefix + ".schema_id", edge.schema_id);
        builder.feed_param(edge_prefix + ".contract_version",
                           static_cast<std::int64_t>(edge.contract_version));
        builder.feed_param(edge_prefix + ".from_type_id", edge.from_type_id);
        builder.feed_param(edge_prefix + ".to_type_id", edge.to_type_id);
        if (edge.connection.resolution != compiler::PlanConnectionResolution::kUnknown) {
            feed_connection(builder, edge_prefix + ".connection", edge.connection);
        }
    }

    for (std::size_t i = 0; i < plan.topological_order.size(); ++i) {
        if (plan.topological_order[i].empty()) {
            return Result<Fingerprint>::Error(invalid_fingerprint_input(
                "execution plan topological order contains an empty node id",
                "plan.topological_order." + std::to_string(i),
                "Regenerate the ExecutionPlan from GraphCompiler."));
        }
        builder.feed_param("topological_order." + std::to_string(i), plan.topological_order[i]);
    }

    return builder.finalize_checked();
}

}  // namespace openocean::cache
