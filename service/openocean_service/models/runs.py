from __future__ import annotations

from pydantic import BaseModel, ConfigDict, Field
from openocean_service.models.run_observation import ConnectionState, ReconciliationState


class RunRequest(BaseModel):
    model_config = ConfigDict(
        json_schema_extra={
            "example": {
                "run_id": "ui-run-001",
                "workflow_name": "UI smoke run",
                "write_report": True,
            }
        }
    )

    run_id: str | None = Field(default=None, description="Optional stable run id.")
    workflow_name: str = Field(default="", description="Human-readable workflow name.")
    write_report: bool = Field(default=True, description="Generate HTML report from RunSnapshot.")
    write_trace: bool = Field(default=False, description="Generate a finalized run-owned .ootrace artifact.")
    external_event_mode: str = Field(default="disabled", description="disabled, record, replay, or live_record.")
    external_event_log: str = Field(default="", description="Workspace-relative .ooevents path.")
    checkpoint: str = Field(default="", description="Workspace-relative .oockpt path.")


class SimulationEventRequest(BaseModel):
    event_id: str
    target_node_id: str
    target_pin_id: str
    time_ns: int = Field(ge=0)
    priority: int = 0
    payload: object = Field(default_factory=dict)


class SimulationStatusResponse(BaseModel):
    ok: bool = True
    run_id: str
    processed_events: int
    emitted_events: int
    pending_events: int
    current_time_ns: int | None = None


class PauseRunRequest(BaseModel):
    reason: str = Field(default="", description="Operator pause reason.")


class ResumeRunRequest(BaseModel):
    run_id: str | None = Field(default=None, description="New run id for the resumed run.")
    workflow_name: str = Field(default="", description="Human-readable resumed workflow name.")
    write_report: bool = Field(default=True, description="Generate HTML report after resume.")


class RunResponse(BaseModel):
    model_config = ConfigDict(
        json_schema_extra={
            "example": {
                "ok": True,
                "run_id": "ui-run-001",
                "session_id": "ui.session.1",
                "lifecycle": "completed",
                "snapshot_path": "E:/workspace/service_state/runs/ui-run-001/snapshot.json",
                "report_path": "E:/workspace/service_state/runs/ui-run-001/report.html",
                "result": {"run_ok": True},
                "status": None,
            }
        }
    )

    ok: bool = Field(description="True only for accepted starts or completed successful runs.")
    run_id: str = Field(description="Run id.")
    session_id: str = Field(description="Session that owns the run.")
    lifecycle: str = Field(description="Run lifecycle state.")
    confirmed_lifecycle: str | None = None
    connection_state: ConnectionState = ConnectionState.HEALTHY
    reconciliation_state: ReconciliationState = ReconciliationState.NONE
    reconciliation_attempts: int = 0
    observation_error: dict | None = None
    request_id: str = ""
    host_generation: int | None = None
    command_receipt: dict | None = None
    snapshot_path: str = Field(default="", description="RunSnapshot path inside workspace.")
    report_path: str = Field(default="", description="HTML report path inside workspace.")
    result: dict | None = Field(default=None, description="Host/Runner status summary.")
    status: dict | None = Field(default=None, description="Structured failure status, if any.")


class EventsResponse(BaseModel):
    ok: bool = Field(default=True, description="True when events were read.")
    run_id: str = Field(description="Run id.")
    event_count: int = Field(description="Number of returned events.")
    dropped_count: int = Field(description="Events dropped from bounded ring buffers.")
    next_sequence: int = Field(description="Pass this as sequence on the next poll.")
    exhausted: bool = Field(description="True when the page reaches the current event tail.")
    events: list[dict] = Field(description="Incremental runtime events.")


class TraceSummaryResponse(BaseModel):
    ok: bool = True
    run_id: str
    summary: dict = Field(description="Bounded summary of the finalized run-owned Trace artifact.")


class TraceEventsResponse(BaseModel):
    ok: bool = True
    run_id: str
    summary: dict
    events: list[dict]
    next_sequence: int
    exhausted: bool


class DebugBreakpointModel(BaseModel):
    breakpoint_id: str
    kind: str = "before_node"
    asset_id: str = ""
    call_site_path: str = ""
    node_id: str = ""
    interface_asset_id: str = ""
    method_id: str = ""


class DebugWatchModel(BaseModel):
    watch_id: str
    kind: str = "node_input"
    asset_id: str = ""
    call_site_path: str = ""
    node_id: str = ""
    pin_id: str = ""
    field_path: str = ""
    state_id: str = ""
    interface_asset_id: str = ""
    method_id: str = ""


class DebugRunRequest(RunRequest):
    debug_session_id: str = ""
    breakpoints: list[DebugBreakpointModel] = Field(default_factory=list, max_length=256)
    watches: list[DebugWatchModel] = Field(default_factory=list, max_length=64)
    pause_timeout_ms: int = Field(default=1_800_000, gt=0)


class DebugBreakpointsRequest(BaseModel):
    breakpoints: list[DebugBreakpointModel] = Field(default_factory=list, max_length=256)


class DebugWatchesRequest(BaseModel):
    watches: list[DebugWatchModel] = Field(default_factory=list, max_length=64)


class DebugStatusResponse(BaseModel):
    ok: bool = True
    debug_session_id: str
    debug: dict = Field(default_factory=dict)
