/// @file node_context.cpp
/// @brief NodeContext 的实现。

#include "openocean/runtime/node_context.hpp"

namespace openocean {
namespace runtime {

void NodeContext::set_input(PortValue port) {
    inputs_[port.name] = std::move(port.data);
}

std::vector<std::string> NodeContext::input_names() const {
    std::vector<std::string> names;
    names.reserve(inputs_.size());
    for (const auto& kv : inputs_) {
        names.push_back(kv.first);
    }
    return names;
}

void NodeContext::log_info(const std::string& message) {
    diagnostics_.push_back(diagnostics::Diagnostic::info(message));
}

void NodeContext::log_error(const std::string& message) {
    diagnostics_.push_back(diagnostics::Diagnostic::error("OO-NODE-ERR", message));
}

void NodeContext::emit_diagnostic(diagnostics::Diagnostic diag) {
    diag.node_id = node_id_;
    diag.run_id  = run_id_;
    diagnostics_.push_back(std::move(diag));
}

}  // namespace runtime
}  // namespace openocean
