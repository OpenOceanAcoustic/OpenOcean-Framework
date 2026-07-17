#pragma once

#include <string>
#include <string_view>
#include <vector>

namespace openocean::app {

inline constexpr std::string_view kApplicationControlContractVersion =
    "openocean.app_host.control.v1";

struct AppControlCommandDescriptor {
    std::string name;
    std::string category;
    std::vector<std::string> required_fields;
    std::string purpose;
    bool scenario_safe = true;
    bool interactive_safe = true;
    bool mutates_graph = false;
    bool controls_run = false;
    bool mutates_project = false;
    bool requires_write_lock = false;
};

[[nodiscard]] const std::vector<AppControlCommandDescriptor>&
application_control_commands();
[[nodiscard]] const AppControlCommandDescriptor* find_application_control_command(
    std::string_view name) noexcept;
[[nodiscard]] bool is_application_control_command(std::string_view name) noexcept;

}  // namespace openocean::app
