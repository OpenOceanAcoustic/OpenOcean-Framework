/// @file run_context.cpp
/// @brief RunContext 的实现。

#include "openocean/runtime/run_context.hpp"
#include "openocean/memory/pool_policy.hpp"

namespace openocean {
namespace runtime {

RunContext::RunContext(std::string run_id, std::string workflow_name)
    : run_id_(std::move(run_id))
    , workflow_name_(std::move(workflow_name))
    , task_pool_(memory::PoolPolicy{.max_capacity = 256})
{
    // 设置日志的 Run ID
    logger_.set_run_id(run_id_);
    logger_.info("RunContext 创建: " + workflow_name_);
}

RunContext::~RunContext() {
    logger_.info("RunContext 销毁: " + workflow_name_);
    // 资源在成员析构时自动释放
}

memory::ObjectPool<Task>& RunContext::task_pool() {
    return task_pool_;
}

resource::ResourceManager& RunContext::resource_manager() {
    return resource_manager_;
}

diagnostics::DiagnosticSink& RunContext::diagnostic_sink() {
    return diagnostic_sink_;
}

logging::Logger& RunContext::logger() {
    return logger_;
}

}  // namespace runtime
}  // namespace openocean
