#include "host_internal.hpp"

namespace openocean::app_host {

[[nodiscard]] std::optional<Json> execute_command(openocean::app::OpenOceanEngine& engine,
                                                  const fs::path& workspace_root,
                                                  const Json& command) {
    if (!command.is_object()) {
        return command_failure("", host_status(openocean::ErrorCode::kTypeMismatch,
                                               "scenario command must be an object", "commands[]",
                                               "Use object commands."));
    }
    const auto name = command.value("command", std::string{});
    if (name.empty()) {
        return command_failure(name, command_field_missing("command", "command"));
    }

    if (auto result = session_commands(engine, workspace_root, command)) return result;
    if (auto result = project_commands(engine, workspace_root, command)) return result;
    if (auto result = graph_commands(engine, workspace_root, command)) return result;
    if (auto result = run_commands(engine, workspace_root, command)) return result;
    return command_failure(
        name,
        host_status(openocean::ErrorCode::kInvalidArgument, "unknown scenario command: " + name,
                    "commands[].command", "Use a supported headless host command."));
}

}  // namespace openocean::app_host
