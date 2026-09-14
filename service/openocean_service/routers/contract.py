from __future__ import annotations

from openocean_service.services.request_boundary import StructuredJsonRoute

from fastapi import APIRouter, Depends

from openocean_service.models.contract import (
    CONTRACT_VERSION,
    ContractEndpoint,
    ContractResponse,
)
from openocean_service.config import ServiceConfig
from openocean_service.services.dependencies import engine_service
from openocean_service.services.engine_service import EngineService

router = APIRouter(route_class=StructuredJsonRoute, tags=["contract"])


def _contract_payload(app_control: dict, config: ServiceConfig) -> ContractResponse:
    endpoints = [
        ContractEndpoint(method="GET", path="/health", purpose="Basic service health."),
        ContractEndpoint(method="GET", path="/ops/health", purpose="Operational health and interactive host state."),
        ContractEndpoint(method="GET", path="/plugins", purpose="List installed plugins."),
        ContractEndpoint(method="POST", path="/plugins/install", purpose="Install a local compressed .apkg or legacy directory package."),
        ContractEndpoint(method="POST", path="/plugins/install-upload", purpose="Upload one browser-selected compressed .apkg and install it."),
        ContractEndpoint(method="GET", path="/plugins/{plugin_id}/{plugin_version}/inspect", purpose="Read installed plugin manifest and payload interface metadata for UI rendering."),
        ContractEndpoint(method="GET", path="/blueprint/node-templates", purpose="List backend-declared plugin, value-control, and sink node templates with field sockets."),
        ContractEndpoint(method="POST", path="/sessions", purpose="Create a UI editing session."),
        ContractEndpoint(method="GET", path="/sessions", purpose="List sessions."),
        ContractEndpoint(method="DELETE", path="/sessions/{session_id}", purpose="Close a session."),
        ContractEndpoint(method="PUT", path="/sessions/{session_id}/blueprint", purpose="Replace the canonical versioned BlueprintDocument."),
        ContractEndpoint(method="GET", path="/sessions/{session_id}/blueprint", purpose="Export the canonical versioned BlueprintDocument."),
        ContractEndpoint(method="PUT", path="/sessions/{session_id}/graph", purpose="Replace the compatibility Graph projection."),
        ContractEndpoint(method="GET", path="/sessions/{session_id}/graph", purpose="Export the compatibility Graph projection."),
        ContractEndpoint(method="PATCH", path="/sessions/{session_id}/graph", purpose="Apply typed graph patch operations."),
        ContractEndpoint(method="POST", path="/sessions/{session_id}/graph/socket-control", purpose="Create a backend-validated value control node and field binding for a plugin input socket."),
        ContractEndpoint(method="POST", path="/sessions/{session_id}/graph/socket-sink", purpose="Create a backend-validated sink node and field binding for a plugin output socket."),
        ContractEndpoint(method="POST", path="/sessions/{session_id}/graph/load-installed-sample", purpose="Load installed plugin sample graph and payload."),
        ContractEndpoint(method="POST", path="/sessions/{session_id}/graph/validate", purpose="Compile/validate graph without running."),
        ContractEndpoint(method="POST", path="/sessions/{session_id}/runs", purpose="Start an interactive run."),
        ContractEndpoint(method="GET", path="/runs/{run_id}", purpose="Poll run status."),
        ContractEndpoint(method="GET", path="/runs/{run_id}/events", purpose="Poll incremental run events by sequence."),
        ContractEndpoint(method="GET", path="/runs/{run_id}/trace/summary", purpose="Read the finalized run-owned Trace summary."),
        ContractEndpoint(method="GET", path="/runs/{run_id}/trace", purpose="Read a bounded filtered Trace page."),
        ContractEndpoint(method="POST", path="/runs/{run_id}/pause", purpose="Request cooperative pause."),
        ContractEndpoint(method="POST", path="/runs/{run_id}/cancel", purpose="Request cooperative cancellation."),
        ContractEndpoint(method="POST", path="/runs/{run_id}/resume", purpose="Resume from a paused RunSnapshot."),
        ContractEndpoint(method="POST", path="/runs/{run_id}/simulation/events", purpose="Submit a bounded external simulation event."),
        ContractEndpoint(method="POST", path="/runs/{run_id}/simulation/close", purpose="Close external simulation input."),
        ContractEndpoint(method="GET", path="/runs/{run_id}/simulation", purpose="Read scheduler progress and event counts."),
        ContractEndpoint(method="GET", path="/runs/{run_id}/snapshot", purpose="Read RunSnapshot JSON content."),
        ContractEndpoint(method="GET", path="/runs/{run_id}/report", purpose="Read generated HTML report content."),
        ContractEndpoint(method="POST", path="/projects/{project_id}/assets", purpose="Create a durable Blueprint asset."),
        ContractEndpoint(method="GET", path="/projects/{project_id}/assets/{asset_id}", purpose="Read a durable Blueprint asset."),
        ContractEndpoint(method="PATCH", path="/projects/{project_id}/assets/{asset_id}", purpose="Rename or move an asset through a transaction."),
        ContractEndpoint(method="DELETE", path="/projects/{project_id}/assets/{asset_id}", purpose="Move an asset to project trash."),
        ContractEndpoint(method="POST", path="/projects/{project_id}/assets/{asset_id}/restore", purpose="Restore an asset from project trash."),
        ContractEndpoint(method="PUT", path="/projects/{project_id}/assets/{asset_id}/language", purpose="Update a typed Blueprint language contract."),
        ContractEndpoint(method="GET", path="/projects/{project_id}/node-templates", purpose="List project-aware builtin, plugin and language node templates."),
    ]
    return ContractResponse(
        ok=True,
        contract_version=CONTRACT_VERSION,
        product_version=config.product_version,
        framework_version=app_control.get("framework_version", "unknown"),
        service_version=config.service_version,
        studio_version=config.studio_version,
        contract_versions={
            "app_host": app_control.get("app_control_contract_version", ""),
            "rest": CONTRACT_VERSION,
        },
        source_commit=config.source_commit,
        build_type=config.build_type,
        target_arch=config.target_arch,
        service_name="OpenOcean FastAPI UI Control Plane",
        endpoints=endpoints,
        lifecycle_states=[
            "idle",
            "running",
            "pausing",
            "paused",
            "completed",
            "failed",
            "cancelled",
        ],
        run_outcomes=[
            "succeeded",
            "completed_with_recovery",
            "failed",
            "cancelled",
            "paused",
        ],
        run_controls=["start", "pause", "cancel", "resume", "status", "events", "debug", "trace"],
        event_polling="Use GET /runs/{run_id}/events?sequence=N; keep next_sequence for the next poll.",
        error_envelope={
            "ok": False,
            "status": {
                "code": "InvalidArgument",
                "message": "Human-readable failure.",
                "field_path": "request.field",
                "suggestion": "Actionable recovery hint.",
            },
        },
        graph_editing={
            "authoring_fact_source": "BlueprintDocument v1",
            "inputs": ["blueprint_document", "node_templates", "socket_control", "socket_sink", "graph_patch", "graph_json_compatibility_projection"],
            "active_run_rule": "Graph mutations are rejected while the session has running, pausing, or paused work.",
            "mapping_rule": "Frontend should prefer backend socket-control/socket-sink APIs; low-level graph patch remains a compatibility/expert path.",
            "socket_rule": "Fixed values are represented as Builtin.Value.* control nodes; field connections are represented as edge.field_bindings.",
            "revision_rule": "Canonical graph patches supply expected_revision and commit atomically; stale revisions are rejected.",
        },
        control_policy={
            "version": 1,
            "unhandled_failure": "graph_failed",
            "default_route_is_edge": False,
            "explicit_failure_edge_overrides_default": True,
        },
        fact_sources=["RunSnapshot", "HTML report generated from RunSnapshot", "run-owned .ootrace for bounded diagnostics", "events_since for live observation"],
        app_control_contract_version=app_control.get("app_control_contract_version", ""),
        app_host_commands=app_control.get("app_host_commands", []),
    )


@router.get("/contract", response_model=ContractResponse, summary="Read the UI control plane contract")
def contract(service: EngineService = Depends(engine_service)) -> ContractResponse:
    return _contract_payload(service.app_control_contract(), service.config)


@router.get("/api/contract", response_model=ContractResponse, summary="Read the UI control plane contract")
def api_contract(service: EngineService = Depends(engine_service)) -> ContractResponse:
    return _contract_payload(service.app_control_contract(), service.config)
