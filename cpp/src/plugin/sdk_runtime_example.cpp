#include "openocean/plugin/sdk.hpp"
#include "openocean/runtime/dag_executor.hpp"
#include "openocean/runtime/run_context.hpp"
#include <nlohmann/json.hpp>
#include <algorithm>
#include <stdexcept>
namespace openocean::plugin {
namespace {
using OrderedJson = nlohmann::ordered_json;
std::string owned(std::string_view text) { return std::string(text); }
[[nodiscard]] const compiler::PlanPinContract* find_pin(
    const std::vector<compiler::PlanPinContract>& pins,
    std::string_view pin_id) noexcept {
    const auto it = std::find_if(pins.begin(), pins.end(), [&](const auto& pin) {
        return pin.pin_id == pin_id;
    });
    return it == pins.end() ? nullptr : &(*it);
}

[[nodiscard]] Status sdk_error(ErrorCode code,
                               std::string message,
                               const compiler::PlanNode& node,
                               std::string pin_id,
                               std::string field_path,
                               std::string suggestion) {
    return Status::Error(code,
                         std::move(message),
                         "plugin.sdk",
                         node.node_id,
                         std::move(pin_id),
                         std::move(field_path),
                         std::move(suggestion));
}

[[nodiscard]] double required_number(const nlohmann::json& object,
                                     std::string_view field,
                                     const compiler::PlanNode& node) {
    const auto it = object.find(std::string(field));
    if (it == object.end() || !it->is_number()) {
        auto status = sdk_error(ErrorCode::kTypeMismatch,
                                "arithmetic payload field is missing or not numeric",
                                node,
                                owned(kArithmeticInputPinId),
                                "payload." + owned(field),
                                "Write a JSON object with numeric lhs and rhs fields.");
        throw std::runtime_error(status.message());
    }
    return it->get<double>();
}

[[nodiscard]] runtime::RunContext::DataPayload bytes_from_json(
    const OrderedJson& json) {
    const auto text = json.dump();
    return runtime::RunContext::DataPayload(text.begin(), text.end());
}


}
compiler::ExecutionPlan arithmetic_example_execution_plan(std::string node_id) {
    if (node_id.empty()) node_id = "arithmetic_sum";

    compiler::PlanNode node;
    node.node_id = node_id;
    node.manifest_node_id = owned(kArithmeticExampleNodeId);
    node.plugin_id = owned(kArithmeticExamplePluginId);
    node.contract_version = 1;
    node.adapter_id = "openocean.sdk.arithmetic.v1";
    node.input_mode = owned(to_string(InputMode::kMemory));
    node.streaming_mode = owned(to_string(StreamingMode::kNone));
    compiler::PlanPinContract input;
    input.pin_id = owned(kArithmeticInputPinId);
    input.schema_id = owned(kArithmeticRequestSchemaId);
    input.contract_version = 1;
    input.type_id = owned(kArithmeticRequestTypeId);
    node.inputs.push_back(std::move(input));

    compiler::PlanPinContract output;
    output.pin_id = owned(kArithmeticOutputPinId);
    output.schema_id = owned(kArithmeticResultSchemaId);
    output.contract_version = 1;
    output.type_id = owned(kArithmeticResultTypeId);
    node.outputs.push_back(std::move(output));

    compiler::ExecutionPlan plan;
    plan.id = "m14_arithmetic_runtime_sample";
    plan.graph_id = "m14_arithmetic_graph";
    plan.version = 1;
    plan.nodes = {std::move(node)};
    plan.topological_order = {node_id};
    return plan;
}

runtime::RunContext::DataPayload arithmetic_example_input_payload(double lhs,
                                                                  double rhs) {
    OrderedJson json;
    json["lhs"] = lhs;
    json["rhs"] = rhs;
    return bytes_from_json(json);
}

Status install_arithmetic_example_executor(runtime::NodeExecutorRegistry& registry) {
    const auto executor = [](const compiler::PlanNode& node,
                             runtime::RunContext& ctx) {
        const auto* input = find_pin(node.inputs, kArithmeticInputPinId);
        const auto* output = find_pin(node.outputs, kArithmeticOutputPinId);
        if (input == nullptr) {
            auto status = sdk_error(ErrorCode::kInvalidArgument,
                                    "arithmetic node is missing input pin",
                                    node,
                                    owned(kArithmeticInputPinId),
                                    "inputs",
                                    "Declare the SDK arithmetic input pin in the ExecutionPlan.");
            throw std::runtime_error(status.message());
        }
        if (output == nullptr) {
            auto status = sdk_error(ErrorCode::kInvalidArgument,
                                    "arithmetic node is missing output pin",
                                    node,
                                    owned(kArithmeticOutputPinId),
                                    "outputs",
                                    "Declare the SDK arithmetic output pin in the ExecutionPlan.");
            throw std::runtime_error(status.message());
        }
        if (!ctx.has_data(node.node_id,
                          input->pin_id,
                          input->schema_id,
                          input->type_id)) {
            auto status = sdk_error(ErrorCode::kMissingDependency,
                                    "arithmetic node input payload is missing",
                                    node,
                                    input->pin_id,
                                    "data.input",
                                    "Provide a JSON request payload before running the SDK sample.");
            throw std::runtime_error(status.message());
        }

        const auto payload = ctx.get_data(node.node_id,
                                          input->pin_id,
                                          input->schema_id,
                                          input->type_id);
        const auto text = std::string(payload.begin(), payload.end());
        const auto parsed = nlohmann::json::parse(text, nullptr, false);
        if (parsed.is_discarded() || !parsed.is_object()) {
            auto status = sdk_error(ErrorCode::kJsonSyntax,
                                    "arithmetic node input payload is not a JSON object",
                                    node,
                                    input->pin_id,
                                    "payload",
                                    "Write a UTF-8 JSON object with lhs and rhs numeric fields.");
            throw std::runtime_error(status.message());
        }

        const auto lhs = required_number(parsed, "lhs", node);
        const auto rhs = required_number(parsed, "rhs", node);
        OrderedJson result;
        result["sum"] = lhs + rhs;
        ctx.put_data(node.node_id,
                     output->pin_id,
                     output->schema_id,
                     output->type_id,
                     bytes_from_json(result));
        ctx.merge_node_provenance_attributes(
            node.node_id,
            std::map<std::string, std::string>{
                {"plugin.id", owned(kArithmeticExamplePluginId)},
                {"plugin.version", owned(kArithmeticExamplePluginVersion)},
                {"manifest_node_id", owned(kArithmeticExampleNodeId)},
                {"sdk.target", owned(to_string(PluginStubTarget::kCppSdk))},
                {"input.schema_id", input->schema_id},
                {"input.schema_version", "1"},
                {"output.schema_id", output->schema_id},
                {"output.schema_version", "1"},
            });
    };

    if (!registry.register_executor(owned(kArithmeticExampleNodeId), executor)) {
        return Status::Error(ErrorCode::kInvalidArgument,
                             "arithmetic SDK executor is already registered",
                             "plugin.sdk",
                             {},
                             {},
                             "manifest_node_id",
                             "Register each SDK executor once per NodeExecutorRegistry.");
    }
    return Status::Ok();
}


}
