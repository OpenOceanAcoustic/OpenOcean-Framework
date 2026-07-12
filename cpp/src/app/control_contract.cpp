#include "openocean/app/control_contract.hpp"

#include <algorithm>

namespace openocean::app {

const std::vector<AppControlCommandDescriptor>& application_control_commands() {
    static const std::vector<AppControlCommandDescriptor> commands{
        {"probe", "host", {}, "Report host, workspace, sessions, and plugin store facts."},
        {"list_control_commands", "host", {}, "Report the stable Application Control command catalog."},
        {"ping", "host", {}, "Check interactive host liveness."},
        {"shutdown", "host", {}, "Request a clean interactive host shutdown.", false, true},

        {"create_session", "session", {"session_id"}, "Create a graph editing session."},
        {"list_sessions", "session", {}, "List active graph editing sessions."},
        {"close_session", "session", {"session_id"}, "Close a graph editing session."},

        {"install_plugin", "plugin", {"apkg"}, "Install a directory .apkg package into the plugin store."},

        {"load_installed_sample", "graph", {"session_id", "plugin_id"}, "Load an installed plugin sample graph and payload.", true, true, true},
        {"set_graph_json", "graph", {"session_id", "graph_json|graph_path"}, "Replace a session graph from inline JSON or a graph file.", true, true, true},
        {"export_graph_json", "graph", {"session_id"}, "Export a session graph as JSON, optionally writing it to disk."},
        {"apply_graph_patch", "graph", {"session_id", "operations"}, "Apply typed graph patch operations.", true, true, true},
        {"list_blueprint_node_templates", "graph", {}, "List backend-declared plugin, value control, and sink templates."},
        {"create_value_control_for_socket", "graph", {"session_id", "target_node_id", "target_pin_id", "target_field"}, "Create a value control node and field binding for an input socket.", true, true, true},
        {"create_sink_for_socket", "graph", {"session_id", "source_node_id", "source_pin_id", "source_field"}, "Create a sink node and field binding for an output socket.", true, true, true},
        {"validate_graph", "graph", {"session_id"}, "Compile and validate a session graph without executing it."},

        {"run_blocking", "run", {"session_id"}, "Run a session graph synchronously through OpenOceanEngine.", true, true, false, true},
        {"start_run", "run", {"session_id"}, "Start an asynchronous session run.", true, true, false, true},
        {"resume_run", "run", {"session_id"}, "Resume from a paused RunSnapshot.", true, true, false, true},
        {"request_pause", "run", {"run_id"}, "Request cooperative pause.", true, true, false, true},
        {"request_cancel", "run", {"run_id"}, "Request cooperative cancellation.", true, true, false, true},
        {"build_report", "run", {"snapshot", "report"}, "Build an HTML report from a RunSnapshot.", true, true, false, true},
        {"events_since", "run", {"run_id"}, "Read incremental live events for a run.", true, true, false, true},
        {"run_status", "run", {"run_id"}, "Read current run status.", true, true, false, true},
        {"resource_status", "run", {}, "Read engine resource ledger and quiescence facts."},
    };
    return commands;
}

const AppControlCommandDescriptor* find_application_control_command(
    std::string_view name) noexcept {
    const auto& commands = application_control_commands();
    const auto it = std::find_if(commands.begin(),
                                 commands.end(),
                                 [&](const AppControlCommandDescriptor& command) {
                                     return command.name == name;
                                 });
    return it == commands.end() ? nullptr : &*it;
}

bool is_application_control_command(std::string_view name) noexcept {
    return find_application_control_command(name) != nullptr;
}

}  // namespace openocean::app
