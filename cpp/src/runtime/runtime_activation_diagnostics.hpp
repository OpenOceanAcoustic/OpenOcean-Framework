#pragma once
#include "openocean/runtime/dag_executor.hpp"
#include "openocean/runtime/run_context.hpp"
#include "openocean/cache/cache_store.hpp"

namespace openocean::runtime::detail {
void emit_runtime_diagnostic(RunContext& ctx, std::string code, std::string message,
                             std::string node_id, std::string pin_id, std::string field_path,
                             std::string suggestion);

void emit_runtime_warning(RunContext& ctx, std::string code, std::string message,
                          std::string node_id, std::string pin_id, std::string field_path,
                          std::string suggestion);

void emit_runtime_contract_diagnostic(RunContext& ctx, const compiler::PlanNode& node,
                                      const Status& status);

bool has_pin(const compiler::PlanNode& node, const std::string& pin_id);

ExecutionResult reject_plan(RunContext& ctx, const compiler::ExecutionPlan& plan, std::string code,
                            std::string message, std::string node_id = {}, std::string pin_id = {},
                            std::string field_path = {}, std::string suggestion = {});
}  // namespace openocean::runtime::detail
