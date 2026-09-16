#pragma once
#include "openocean/cache/cache_store.hpp"
#include "openocean/runtime/dag_executor.hpp"
#include "openocean/runtime/run_context.hpp"

namespace openocean::runtime::detail {
Result<cache::CacheEntry> read_runtime_cache(cache::CacheStore& store, const cache::CacheKey& key);
Status write_runtime_cache(cache::CacheStore& store, const cache::CacheKey& key,
                           const cache::CacheEntry& entry);
Result<cache::CacheKey> build_runtime_node_cache_key(const compiler::ExecutionPlan& plan,
                                                     const compiler::PlanNode& node,
                                                     RunContext& ctx);

Result<cache::CacheEntry> build_runtime_node_cache_entry(const compiler::PlanNode& node,
                                                         RunContext& ctx);

Status restore_runtime_node_cache_entry(const compiler::PlanNode& node,
                                        const cache::CacheEntry& entry, RunContext& ctx);
}  // namespace openocean::runtime::detail
