#include "openocean/io/json.hpp"
/// @file dag_executor.cpp
/// @brief DAGExecutor — 完整 DAG 调度 + 缓存 + 事件链 + 失败传播。
///
/// P0 修复（第三轮审计）：
///   1. thread_pool 从 RunContext 获取（不再本地创建）。
///   2. 执行前检查 cache_store()，命中则 SkippedByCache。
///   3. 每个任务生命周期变更发出 ExecutionEvent（M06 provenance）。
///   4. 失败传播：上游失败 → 递归取消下游。
///   5. 取消分支：pending 任务也计入 result.cancelled。

#include <cerrno>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <limits>
#include <nlohmann/json.hpp>
#include <optional>
#include <string_view>
#include <utility>
#include <vector>

#include "openocean/runtime/dag_executor.hpp"
#include "openocean/runtime/run_context.hpp"
#include "runtime_input_binding.hpp"
#include "runtime_mapping.hpp"

namespace openocean::runtime {
namespace detail {}
using namespace detail;
namespace detail {
enum class JsonPathReadCode : std::uint8_t {
    kOk,
    kInvalidPath,
    kMissing,
    kTypeMismatch,
};

struct JsonPathReadResult {
    JsonPathReadCode code = JsonPathReadCode::kInvalidPath;
    nlohmann::json value;
    std::string token;
    std::string traversed_path;
};

JsonPathReadResult read_json_path(const nlohmann::json& root, const core::FieldPath& path) {
    auto read = path.read(root);
    if (read.ok()) return {JsonPathReadCode::kOk, std::move(read).value(), {}, {}};
    return {read.status().code() == ErrorCode::kFieldMissing ? JsonPathReadCode::kMissing
                                                             : JsonPathReadCode::kTypeMismatch,
            {},
            {},
            path.to_json().dump()};
}

Status mapping_status(ErrorCode code, std::string message, const compiler::PlanEdge& edge,
                      const contracts::FieldBinding& binding, std::string_view suffix,
                      std::string suggestion);

Status write_json_path(nlohmann::json& root, const core::FieldPath& path, nlohmann::json value,
                       const compiler::PlanEdge& edge,
                       const contracts::FieldBinding& binding) {
    auto status = path.assign(root, std::move(value), true);
    if (status.ok()) return status;
    if (status.code() == ErrorCode::kTypeMismatch) {
        return mapping_status(ErrorCode::kTypeMismatch,
                              "M16 declarative mapping target path traversed a non-object value",
                              edge, binding, ".target_path",
                              "Write nested fields through JSON objects only.");
    }
    return mapping_status(ErrorCode::kInvalidArgument,
                          "M16 declarative mapping target path is invalid", edge, binding,
                          ".target_path", "Use a bounded structured target path.");
}

std::string binding_field_path(const compiler::PlanEdge& edge,
                               const contracts::FieldBinding& binding,
                               std::string_view suffix = {}) {
    std::string path = "edges." + edge.edge_id + ".field_bindings." + binding.target_field;
    path.append(suffix);
    return path;
}

Status mapping_status(ErrorCode code, std::string message, const compiler::PlanEdge& edge,
                      const contracts::FieldBinding& binding, std::string_view suffix,
                      std::string suggestion) {
    return Status::Error(code, std::move(message), "runtime", edge.to_node_id, edge.to_pin_id,
                         binding_field_path(edge, binding, suffix), std::move(suggestion));
}

bool contains_nul(std::string_view text) noexcept {
    return text.find('\0') != std::string_view::npos;
}

struct MappingValue {
    bool present = false;
    nlohmann::json value;
};

Status json_path_status(const compiler::PlanEdge& edge, const contracts::FieldBinding& binding,
                        const JsonPathReadResult& read, std::string_view suffix,
                        std::string_view operation_name) {
    if (read.code == JsonPathReadCode::kInvalidPath) {
        return mapping_status(ErrorCode::kInvalidArgument,
                              "M16 declarative mapping path is invalid", edge, binding, suffix,
                              "Use a non-empty dot path without empty segments for " +
                                  std::string(operation_name) + ".");
    }
    if (read.code == JsonPathReadCode::kTypeMismatch) {
        return mapping_status(ErrorCode::kTypeMismatch,
                              "M16 declarative mapping path traversed a non-container value", edge,
                              binding, suffix, "Select through JSON objects or arrays only.");
    }
    return Status::Ok();
}

Status resolve_binding_source(const compiler::PlanEdge& edge,
                              const contracts::FieldBinding& binding,
                              const nlohmann::json& source_json, MappingValue& output) {
    if (!binding.target_path) {
        return mapping_status(ErrorCode::kInvalidArgument,
                              "M16 declarative mapping target field is empty", edge, binding,
                              ".target_field",
                              "Regenerate the ExecutionPlan from validated field bindings.");
    }
    if (binding.source.type == contracts::BindingSourceType::kFixedValue) {
        output.present = true;
        if (!binding.source.literal)
            return mapping_status(ErrorCode::kInvalidArgument,
                                  "Fixed binding literal was not prepared", edge, binding,
                                  ".source.literal", "Compile the binding before execution.");
        output.value = *binding.source.literal;
        return Status::Ok();
    }
    if (binding.source.type == contracts::BindingSourceType::kUpstreamField) {
        const auto read = read_json_path(source_json, binding.source.path.value());
        if (read.code == JsonPathReadCode::kOk) {
            output.present = true;
            output.value = read.value;
            return Status::Ok();
        }
        if (read.code == JsonPathReadCode::kMissing) {
            output.present = false;
            output.value = nullptr;
            return Status::Ok();
        }
        return json_path_status(edge, binding, read, ".source.field_path", "upstream_field");
    }
    return mapping_status(ErrorCode::kNotImplemented,
                          "M16 declarative binding source is not supported by Runtime", edge,
                          binding, ".source.type",
                          "Use fixed_value or upstream_field here, or register an adapter.");
}

Status apply_numeric_mapping(nlohmann::json& value, double argument,
                             contracts::MappingOperationKind kind, const compiler::PlanEdge& edge,
                             const contracts::FieldBinding& binding, std::string_view suffix) {
    if (value.is_number()) {
        const double input = value.get<double>();
        if (!std::isfinite(input)) {
            return mapping_status(ErrorCode::kInvalidArgument,
                                  "M16 numeric mapping input is not finite", edge, binding, suffix,
                                  "Reject NaN and Infinity before declarative mapping.");
        }
        const double output =
            kind == contracts::MappingOperationKind::kScale ? input * argument : input + argument;
        if (!std::isfinite(output)) {
            return mapping_status(ErrorCode::kInvalidArgument,
                                  "M16 numeric mapping produced a non-finite value", edge, binding,
                                  suffix, "Use bounded numeric mapping parameters and inputs.");
        }
        value = output;
        return Status::Ok();
    }
    if (value.is_array()) {
        for (std::size_t i = 0; i < value.size(); ++i) {
            std::string element_suffix(suffix);
            element_suffix += ".value[";
            element_suffix += std::to_string(i);
            element_suffix += "]";
            auto status =
                apply_numeric_mapping(value[i], argument, kind, edge, binding, element_suffix);
            if (!status.ok()) return status;
        }
        return Status::Ok();
    }
    return mapping_status(
        ErrorCode::kTypeMismatch, "M16 numeric mapping requires a number or numeric array", edge,
        binding, suffix, "Use scale/offset only for numeric JSON values or numeric arrays.");
}

Status apply_mapping_operations(const compiler::PlanEdge& edge,
                                const contracts::FieldBinding& binding, MappingValue& current) {
    for (std::size_t i = 0; i < binding.mapping.operations.size(); ++i) {
        const auto& op = binding.mapping.operations[i];
        const auto op_suffix = ".mapping." + std::to_string(i);
        if (op.kind == contracts::MappingOperationKind::kUnknown) {
            return mapping_status(ErrorCode::kInvalidArgument,
                                  "M16 declarative mapping operation kind is unknown", edge,
                                  binding, op_suffix + ".kind",
                                  "Use a supported M16.1 declarative mapping operation.");
        }
        if (contracts::is_deferred_mapping_operation(op.kind)) {
            return mapping_status(
                ErrorCode::kNotImplemented, "M16 declarative mapping operation is deferred", edge,
                binding, op_suffix + ".kind",
                "Use an adapter for unit conversion, reshape, slice, merge, or split.");
        }
        if (!contracts::is_supported_declarative_mapping_operation(op.kind)) {
            return mapping_status(ErrorCode::kNotImplemented,
                                  "M16 declarative mapping operation is not supported by Runtime",
                                  edge, binding, op_suffix + ".kind",
                                  "Use a registered adapter for unsupported mapping operations.");
        }
        if (contains_nul(op.argument)) {
            return mapping_status(ErrorCode::kInvalidArgument,
                                  "M16 declarative mapping argument contains NUL", edge, binding,
                                  op_suffix + ".argument", "Use text-safe mapping arguments only.");
        }
        if (contracts::mapping_operation_requires_argument(op.kind) && op.argument.empty() &&
            !op.path && !op.argument_value) {
            return mapping_status(ErrorCode::kInvalidArgument,
                                  "M16 declarative mapping operation requires an argument", edge,
                                  binding, op_suffix + ".argument",
                                  "Provide the required mapping argument.");
        }

        switch (op.kind) {
            case contracts::MappingOperationKind::kRename:
                break;
            case contracts::MappingOperationKind::kDefaultValue:
                if (!current.present || current.value.is_null()) {
                    current.present = true;
                    if (!op.argument_value)
                        return mapping_status(
                            ErrorCode::kInvalidArgument, "Default mapping value was not prepared",
                            edge, binding, op_suffix, "Compile the mapping before execution.");
                    current.value = *op.argument_value;
                }
                break;
            case contracts::MappingOperationKind::kSelect: {
                if (!current.present) break;
                const auto read = read_json_path(current.value, op.path.value());
                if (read.code == JsonPathReadCode::kOk) {
                    current.value = read.value;
                    current.present = true;
                    break;
                }
                if (read.code == JsonPathReadCode::kMissing) {
                    current.present = false;
                    current.value = nullptr;
                    break;
                }
                return json_path_status(edge, binding, read, op_suffix + ".argument", "select");
            }
            case contracts::MappingOperationKind::kScale:
            case contracts::MappingOperationKind::kOffset: {
                if (!current.present) {
                    return mapping_status(ErrorCode::kMissingDependency,
                                          "M16 numeric mapping input is missing", edge, binding,
                                          op_suffix + ".argument",
                                          "Provide the upstream field before scale/offset or place "
                                          "default_value first.");
                }
                const auto numeric_argument =
                    op.argument_value && op.argument_value->is_number()
                        ? std::optional<double>(op.argument_value->get<double>())
                        : std::nullopt;
                if (!numeric_argument.has_value()) {
                    return mapping_status(ErrorCode::kInvalidArgument,
                                          "M16 numeric mapping argument must be a finite number",
                                          edge, binding, op_suffix + ".argument",
                                          "Use a finite floating point value such as 1.0 or -3.5.");
                }
                auto status = apply_numeric_mapping(current.value, *numeric_argument, op.kind, edge,
                                                    binding, op_suffix);
                if (!status.ok()) return status;
                break;
            }
            case contracts::MappingOperationKind::kSlice:
            case contracts::MappingOperationKind::kReshape:
            case contracts::MappingOperationKind::kUnitConvert:
            case contracts::MappingOperationKind::kMerge:
            case contracts::MappingOperationKind::kSplit:
            case contracts::MappingOperationKind::kUnknown:
                break;
        }
    }
    return Status::Ok();
}

Status materialize_declarative_mapping(const compiler::PlanEdge& edge, RunContext& ctx) {
    const auto upstream_schema = edge.connection.upstream_schema_id.empty()
                                     ? edge.schema_id
                                     : edge.connection.upstream_schema_id;
    const auto downstream_schema = edge.connection.downstream_schema_id.empty()
                                       ? edge.schema_id
                                       : edge.connection.downstream_schema_id;
    if (!ctx.has_data(edge.from_node_id, edge.from_pin_id, upstream_schema, edge.from_type_id)) {
        return missing_upstream_payload_status(edge, upstream_schema);
    }
    const auto payload =
        ctx.get_data(edge.from_node_id, edge.from_pin_id, upstream_schema, edge.from_type_id);
    const auto text = std::string(payload.begin(), payload.end());
    auto source = io::parse_json(text);
    if (!source.ok()) return source.status();
    const auto& source_json = source.value();
    if (!source_json.is_object()) {
        return Status::Error(ErrorCode::kInvalidArgument,
                             "M13 declarative mapping requires JSON object payload", "runtime",
                             edge.to_node_id, edge.to_pin_id, "edges." + edge.edge_id + ".payload",
                             "Use an adapter for binary or schema-private payloads.");
    }

    nlohmann::json target = nlohmann::json::object();
    if (ctx.has_data(edge.to_node_id, edge.to_pin_id, downstream_schema, edge.to_type_id)) {
        const auto existing_payload =
            ctx.get_data(edge.to_node_id, edge.to_pin_id, downstream_schema, edge.to_type_id);
        const auto existing_text = std::string(existing_payload.begin(), existing_payload.end());
        auto parsed_target = io::parse_json(existing_text);
        if (!parsed_target.ok()) return parsed_target.status();
        target = std::move(parsed_target).value();
        if (!target.is_object()) {
            return Status::Error(
                ErrorCode::kInvalidArgument,
                "M16 declarative mapping target overlay requires JSON object payload", "runtime",
                edge.to_node_id, edge.to_pin_id, "edges." + edge.edge_id + ".target",
                "Provide a UTF-8 JSON object as the node default payload.");
        }
    }
    for (const auto& declared_binding : edge.connection.field_bindings) {
        auto binding = declared_binding;
        auto status = contracts::prepare_binding_paths(binding);
        if (!status.ok()) {
            if (!declared_binding.target_path &&
                !core::FieldPath::parse_legacy_dot(declared_binding.target_field).ok()) {
                return mapping_status(ErrorCode::kInvalidArgument,
                                      "M16 declarative mapping target path is invalid", edge,
                                      declared_binding, ".target_path",
                                      "Use a non-empty path without empty segments.");
            }
            return status;
        }
        MappingValue value;
        status = resolve_binding_source(edge, binding, source_json, value);
        if (!status.ok()) return status;
        status = apply_mapping_operations(edge, binding, value);
        if (!status.ok()) return status;
        if (!value.present) {
            return mapping_status(ErrorCode::kMissingDependency,
                                  "M16 declarative mapping source field is missing", edge, binding,
                                  ".source.field_path",
                                  "Connect a payload that exposes the declared upstream field, add "
                                  "default_value, or use an adapter.");
        }
        status = write_json_path(target, binding.target_path.value(), std::move(value.value), edge,
                                 binding);
        if (!status.ok()) return status;
    }

    const auto output = target.dump();
    ctx.put_data(edge.to_node_id, edge.to_pin_id, downstream_schema, edge.to_type_id,
                 RunContext::DataPayload(output.begin(), output.end()));
    auto attrs = connection_provenance_attributes(edge);
    attrs[connection_prefix(edge) + ".materialized"] = "true";
    ctx.merge_node_provenance_attributes(edge.to_node_id, std::move(attrs));
    return Status::Ok();
}

}  // namespace detail

}  // namespace openocean::runtime
