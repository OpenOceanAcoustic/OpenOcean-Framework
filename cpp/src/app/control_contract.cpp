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

        {"create_project", "project", {"project_root", "name"}, "Create and open a durable Blueprint project.", true, true, false, false, true, true},
        {"open_project", "project", {"project_root"}, "Open a Blueprint project read-write or read-only.", true, true},
        {"close_project", "project", {"project_id"}, "Close a project and release its writer lock.", true, true, false, false, true, false},
        {"project_status", "project", {"project_id"}, "Read project lock, sequence and asset facts."},
        {"list_blueprint_assets", "asset", {"project_id"}, "List authoritative project asset projections."},
        {"get_blueprint_asset", "asset", {"project_id", "asset_id"}, "Read one authoritative Blueprint asset."},
        {"create_blueprint_asset", "asset", {"project_id", "asset_type", "display_name"}, "Create one Blueprint asset through a durable transaction.", true, true, false, false, true, true},
        {"rename_blueprint_asset", "asset", {"project_id", "asset_id", "display_name", "relative_path"}, "Rename or move an asset without changing its AssetId.", true, true, false, false, true, true},
        {"delete_blueprint_asset", "asset", {"project_id", "asset_id"}, "Move an unreferenced asset to project trash.", true, true, false, false, true, true},
        {"restore_blueprint_asset", "asset", {"project_id", "asset_id"}, "Restore a deleted asset with its original AssetId.", true, true, false, false, true, true},
        {"update_blueprint_language_contract", "language", {"project_id", "asset_id", "language"}, "Replace a typed Blueprint language contract through a durable transaction.", true, true, false, false, true, true},
        {"apply_blueprint_transaction", "transaction", {"project_id", "transaction"}, "Apply one durable multi-command project transaction.", true, true, false, false, true, true},
        {"undo_project_transaction", "transaction", {"project_id"}, "Append an inverse project transaction.", true, true, false, false, true, true},
        {"redo_project_transaction", "transaction", {"project_id"}, "Append a forward project transaction.", true, true, false, false, true, true},
        {"project_history", "transaction", {"project_id"}, "Read persistent project transaction history."},
        {"bind_session_to_asset", "asset", {"session_id", "project_id", "asset_id"}, "Bind one Engine session to a durable Blueprint asset.", true, true, true},
        {"save_project_checkpoint", "project", {"project_id"}, "Materialize working assets and record a project checkpoint.", true, true, false, false, true, true},
        {"autosave_blueprint_asset", "recovery", {"project_id", "asset_id"}, "Write a non-canonical Blueprint recovery candidate.", true, true, false, false, true, true},
        {"project_recovery_candidates", "recovery", {"project_id"}, "List Blueprint recovery candidates."},
        {"recover_blueprint_asset", "recovery", {"project_id", "candidate_id"}, "Append a recovery transaction from an autosave.", true, true, false, false, true, true},
        {"discard_project_recovery_candidate", "recovery", {"project_id", "candidate_id"}, "Discard one recovery candidate.", true, true, false, false, true, true},
        {"empty_project_trash", "project", {"project_id"}, "Permanently remove deleted project assets; this cannot be undone.", true, true, false, false, true, true},
        {"diff_blueprint_assets", "asset", {"project_id", "before_asset_id", "after_asset_id"}, "Compute stable semantic Blueprint diff."},

        {"inspect_composite_package", "composite", {"plugin_id"}, "Inspect immutable composite Blueprint package facts."},
        {"resolve_package_dependency_graph", "composite", {"plugin_id"}, "Resolve the exact recursive composite package dependency lock."},
        {"derive_composite_to_project", "composite", {"project_id", "plugin_id"}, "Derive immutable packaged Blueprint assets into a transactional project working copy.", true, true, false, false, true, true},
        {"build_composite_package", "composite", {"project_id", "plugin_id", "plugin_version", "display_name", "output_path"}, "Build a derived package or publish a project root Blueprint through the Official Builder.", true, true, false, false, true, true},
        {"validate_composite_package", "composite", {"package_path"}, "Validate a composite package without interpreting its Blueprint in the host adapter."},

        {"install_plugin", "plugin", {"apkg"}, "Install a directory .apkg package into the plugin store."},

        {"load_installed_sample", "graph", {"session_id", "plugin_id"}, "Load an installed plugin sample graph and payload.", true, true, true},
        {"set_graph_json", "graph", {"session_id", "graph_json|graph_path"}, "Replace a session graph from inline JSON or a graph file.", true, true, true},
        {"export_graph_json", "graph", {"session_id"}, "Export a session graph as JSON, optionally writing it to disk."},
        {"apply_graph_patch", "graph", {"session_id", "operations"}, "Apply typed graph patch operations.", true, true, true},
        {"set_graph_execution_model", "graph", {"session_id", "execution_model"}, "Explicitly select dataflow or hybrid_token execution semantics.", true, true, true},
        {"list_blueprint_node_templates", "graph", {}, "List backend-declared plugin, value control, and sink templates."},
        {"recommend_adapters", "graph", {"source_schema_id", "target_schema_id"}, "List explicit installed adapters for two schema contracts without mutating the graph."},
        {"create_value_control_for_socket", "graph", {"session_id", "target_node_id", "target_pin_id", "target_field"}, "Create a value control node and field binding for an input socket.", true, true, true},
        {"create_sink_for_socket", "graph", {"session_id", "source_node_id", "source_pin_id", "source_field"}, "Create a sink node and field binding for an output socket.", true, true, true},
        {"create_node_from_template", "graph", {"session_id", "template_id"}, "Create a backend-declared node template.", true, true, true},
        {"update_node_plugin_reference", "graph", {"session_id", "node_id", "template_id", "expected_revision"}, "Explicitly update one call site while preserving compatible bindings.", true, true, true},
        {"create_flow_node", "graph", {"session_id", "kind"}, "Create one Framework-owned control-flow node.", true, true, true},
        {"connect_blueprint_sockets", "graph", {"session_id", "source_node_id", "source_pin_id", "target_node_id", "target_pin_id"}, "Connect typed data field sockets.", true, true, true},
        {"connect_exec_sockets", "graph", {"session_id", "source_node_id", "source_pin_id", "target_node_id", "target_pin_id"}, "Connect two execution-token sockets.", true, true, true},
        {"validate_graph", "graph", {"session_id"}, "Compile and validate a session graph without executing it."},
        {"validate_blueprint_asset", "language", {"project_id", "asset_id"}, "Compile a project Blueprint asset and all callable dependencies."},
        {"run_blueprint_asset", "language", {"project_id", "asset_id"}, "Run a compiled Blueprint language asset through Runner.", true, true, false, true},
        {"inspect_function_signature", "language", {"project_id", "asset_id"}, "Read one typed function signature."},
        {"list_interface_bindings", "language", {"project_id", "asset_id"}, "Read compile-time interface bindings."},
        {"language_program_status", "language", {"run_id"}, "Read durable Blueprint language facts from RunSnapshot."},

        {"run_blocking", "run", {"session_id"}, "Run a session graph synchronously through OpenOceanEngine.", true, true, false, true},
        {"start_run", "run", {"session_id"}, "Start an asynchronous session run.", true, true, false, true},
        {"resume_run", "run", {"session_id"}, "Resume from a paused RunSnapshot.", true, true, false, true},
        {"request_pause", "run", {"run_id"}, "Request cooperative pause.", true, true, false, true},
        {"request_cancel", "run", {"run_id"}, "Request cooperative cancellation.", true, true, false, true},
        {"start_debug_run", "debug", {"session_id"}, "Start a run-scoped Blueprint debug session.", true, true, false, true},
        {"debug_status", "debug", {"debug_session_id"}, "Read debugger state and current boundary.", true, true, false, true},
        {"set_debug_breakpoints", "debug", {"debug_session_id", "breakpoints"}, "Replace run-scoped breakpoints while created or paused.", true, true, false, true},
        {"set_debug_watches", "debug", {"debug_session_id", "watches"}, "Replace bounded schema watches while created or paused.", true, true, false, true},
        {"debug_continue", "debug", {"debug_session_id"}, "Continue to the next breakpoint.", true, true, false, true},
        {"debug_step_into", "debug", {"debug_session_id"}, "Enter a Blueprint callable activation.", true, true, false, true},
        {"debug_step_over", "debug", {"debug_session_id"}, "Complete the current node atomically.", true, true, false, true},
        {"debug_step_event", "debug", {"debug_session_id"}, "Complete one simulation event activation.", true, true, false, true},
        {"debug_call_stack", "debug", {"debug_session_id"}, "Read the current Blueprint call stack.", true, true, false, true},
        {"debug_watch_values", "debug", {"debug_session_id"}, "Read bounded watch summaries.", true, true, false, true},
        {"close_debug_session", "debug", {"debug_session_id"}, "Cancel and close a debug session.", true, true, false, true},
        {"submit_external_event", "simulation", {"run_id", "event_id", "target_node_id", "target_pin_id", "time_ns"}, "Submit one bounded external event to a live simulation.", true, true, false, true},
        {"close_external_event_input", "simulation", {"run_id"}, "Close live simulation input so an empty queue may complete.", true, true, false, true},
        {"simulation_status", "simulation", {"run_id"}, "Read deterministic scheduler progress and pending event facts.", true, true, false, true},
        {"build_report", "run", {"snapshot", "report"}, "Build an HTML report from a RunSnapshot.", true, true, false, true},
        {"events_since", "run", {"run_id"}, "Read incremental live events for a run.", true, true, false, true},
        {"trace_summary", "trace", {"run_id"}, "Read the bounded summary of a finalized run-owned Trace artifact."},
        {"trace_events", "trace", {"run_id"}, "Read a filtered, paginated page from a finalized run-owned Trace artifact."},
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
