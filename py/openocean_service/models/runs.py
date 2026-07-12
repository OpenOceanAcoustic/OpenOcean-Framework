from __future__ import annotations

from pydantic import BaseModel, ConfigDict, Field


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
    events: list[dict] = Field(description="Incremental runtime events.")
