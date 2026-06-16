#pragma once
/// @file node_context.hpp
/// @brief NodeContext — 节点执行时的上下文（输入数据、输出通道、日志）。
///
/// 每个节点执行时由 DAGExecutor 创建 NodeContext 并传递给节点的 execute 回调。
/// 节点通过 NodeContext 读取输入、写入输出、记录日志和诊断。
///
/// 使用示例：
/// @code
///   void my_node(NodeContext& ctx) {
///     auto input = ctx.get_input<double>("frequency");
///     double result = process(*input);
///     ctx.set_output("result", result);
///     ctx.log_info("处理完成");
///   }
/// @endcode

#include "openocean/base/status.hpp"
#include "openocean/base/result.hpp"
#include "openocean/diagnostics/diagnostic_sink.hpp"

#include <any>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace openocean {
namespace runtime {

/// @brief 单个端口的输入/输出值。
struct PortValue {
    std::string name;        ///< 端口名称
    std::any data;           ///< 数据（类型擦除）
    std::string type_name;   ///< 类型名称（用于调试：typeid(T).name()）
};

/// @brief 节点执行结果。
struct NodeResult {
    Status status;                          ///< 执行状态
    std::vector<PortValue> outputs;         ///< 输出端口数据
    std::vector<diagnostics::Diagnostic> diagnostics; ///< 诊断消息

    /// @brief 便利：创建成功结果。
    [[nodiscard]] static NodeResult success() noexcept {
        return NodeResult{Status::Ok(), {}, {}};
    }

    /// @brief 便利：创建失败结果。
    [[nodiscard]] static NodeResult failure(ErrorCode code, std::string message) noexcept {
        NodeResult r;
        r.status = Status::Error(code, std::move(message));
        return r;
    }
};

/// @brief 节点执行上下文。
///
/// 提供输入读取、输出写入、日志记录和诊断收集的接口。
/// 线程安全：仅在单线程内使用（每个节点独占一个 NodeContext）。
class NodeContext {
public:
    /// @brief 构造（由 DAGExecutor 调用）。
    /// @param node_id 节点标识。
    /// @param run_id 运行标识。
    NodeContext(std::string node_id, std::string run_id)
        : node_id_(std::move(node_id))
        , run_id_(std::move(run_id)) {}

    // -------------------------------------------------------------------------
    // 标识
    // -------------------------------------------------------------------------

    [[nodiscard]] const std::string& node_id() const noexcept { return node_id_; }
    [[nodiscard]] const std::string& run_id()  const noexcept { return run_id_; }

    // -------------------------------------------------------------------------
    // 输入
    // -------------------------------------------------------------------------

    /// @brief 设置输入端口数据（由 DAGExecutor 在节点执行前调用）。
    void set_input(PortValue port);

    /// @brief 获取输入数据（类型安全）。
    /// @tparam T 期望的数据类型。
    /// @param port_name 端口名称。
    /// @return 数据指针，如果端口不存在或类型不匹配则返回 nullptr。
    template <typename T>
    [[nodiscard]] const T* get_input(const std::string& port_name) const {
        auto it = inputs_.find(port_name);
        if (it == inputs_.end()) return nullptr;
        return std::any_cast<T>(&it->second);
    }

    /// @brief 获取所有输入端口名。
    [[nodiscard]] std::vector<std::string> input_names() const;

    // -------------------------------------------------------------------------
    // 输出
    // -------------------------------------------------------------------------

    /// @brief 设置输出端口数据。
    template <typename T>
    void set_output(const std::string& port_name, T&& value) {
        outputs_.push_back(PortValue{
            port_name,
            std::any(std::forward<T>(value)),
            typeid(T).name()
        });
    }

    /// @brief 获取所有输出（由 DAGExecutor 在节点执行后收集）。
    [[nodiscard]] std::vector<PortValue> take_outputs() {
        return std::move(outputs_);
    }

    // -------------------------------------------------------------------------
    // 日志
    // -------------------------------------------------------------------------

    /// @brief 记录信息日志。
    void log_info(const std::string& message);

    /// @brief 记录错误日志。
    void log_error(const std::string& message);

    /// @brief 发出诊断消息。
    void emit_diagnostic(diagnostics::Diagnostic diag);

    /// @brief 获取诊断消息（由 DAGExecutor 在节点执行后收集）。
    [[nodiscard]] std::vector<diagnostics::Diagnostic> take_diagnostics() {
        return std::move(diagnostics_);
    }

private:
    std::string node_id_;
    std::string run_id_;
    std::unordered_map<std::string, std::any> inputs_;
    std::vector<PortValue> outputs_;
    std::vector<diagnostics::Diagnostic> diagnostics_;
};

}  // namespace runtime
}  // namespace openocean
