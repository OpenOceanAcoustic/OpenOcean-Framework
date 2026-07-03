from __future__ import annotations

from pydantic import BaseModel


class RunRequest(BaseModel):
    run_id: str | None = None
    workflow_name: str = ""
    write_report: bool = True


class PauseRunRequest(BaseModel):
    reason: str = ""


class ResumeRunRequest(BaseModel):
    run_id: str | None = None
    workflow_name: str = ""
    write_report: bool = True


class RunResponse(BaseModel):
    ok: bool
    run_id: str
    session_id: str
    lifecycle: str
    snapshot_path: str = ""
    report_path: str = ""
    result: dict | None = None
    status: dict | None = None


class EventsResponse(BaseModel):
    ok: bool = True
    run_id: str
    event_count: int
    dropped_count: int
    next_sequence: int
    events: list[dict]
