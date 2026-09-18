from __future__ import annotations

from pydantic import BaseModel, Field

from openocean_service.models.common import StatusPayload


class OpsCheck(BaseModel):
    name: str
    ok: bool
    message: str = ""


class OpsHealthResponse(BaseModel):
    ok: bool
    status: str
    service: str
    python_version: str
    fastapi_version: str
    product_version: str
    source_commit: str
    build_type: str
    target_arch: str
    checks: list[OpsCheck]


class OpsConfigResponse(BaseModel):
    ok: bool
    repo_root: str
    workspace_root: str
    service_state_root: str
    app_host_path: str
    command_timeout_seconds: float
    max_stdout_bytes: int
    max_stderr_bytes: int
    log_path: str
    log_max_bytes: int
    log_backup_count: int


class OpsStateResponse(BaseModel):
    ok: bool
    sessions: int
    runs: int
    scenarios: int
    results: int
    run_artifact_dirs: int
    service_log_bytes: int


class ResourceObservationResponse(BaseModel):
    active_runs: int
    queued_thread_tasks: int
    active_thread_tasks: int
    active_process_workers: int
    idle_process_workers: int
    active_process_leases: int
    shared_allocations: int
    shared_bytes: int
    managed_temp_directories: int


class OpsResourcesResponse(BaseModel):
    ok: bool
    quiescent: bool
    status: StatusPayload
    current: ResourceObservationResponse
    peak: ResourceObservationResponse
    sample_count: int
    dropped_count: int


class OpsRunSummary(BaseModel):
    run_id: str
    session_id: str
    lifecycle: str
    snapshot_path: str = ""
    report_path: str = ""
    created_unix: float
    updated_unix: float


class OpsRunsResponse(BaseModel):
    ok: bool
    lifecycle: str | None = None
    runs: list[OpsRunSummary]
    next_cursor: str | None = None


class OpsRunsPageResponse(BaseModel):
    ok: bool
    runs: list[OpsRunSummary]
    next_cursor: str | None = None


class ReconcileRequest(BaseModel):
    dry_run: bool = True
    stuck_seconds: int = Field(default=600, ge=1, le=86_400)
    after: str = Field(default="", max_length=4096)
    limit: int = Field(default=100, ge=1, le=1000)


class ReconcileResponse(BaseModel):
    ok: bool
    dry_run: bool
    stuck_seconds: int
    reconciled: list[str]
    candidates: list[str]
    next_cursor: str | None = None


class CleanupRequest(BaseModel):
    scenario_retention_seconds: int = Field(default=21_600, ge=0, le=2_592_000)
    result_retention_seconds: int = Field(default=21_600, ge=0, le=2_592_000)
    run_retention_seconds: int = Field(default=86_400, ge=0, le=7_776_000)


class CleanupItem(BaseModel):
    kind: str
    path: str
    bytes: int = 0
    reason: str = ""


class CleanupResponse(BaseModel):
    ok: bool
    dry_run: bool
    candidates: list[CleanupItem]
    deleted: list[CleanupItem]
    failed: list[CleanupItem]
    skipped: list[CleanupItem]


class RecentLogsResponse(BaseModel):
    ok: bool
    log_path: str
    limit: int
    lines: list[str]


class RunFaultResponse(BaseModel):
    run_id: str
    scope: str
    resource: str
    recovery_condition: str
    attempts: int
    retry_state: str


class FaultListResponse(BaseModel):
    ok: bool
    faults: list[RunFaultResponse]


class FaultRetryResponse(BaseModel):
    ok: bool
    retry_accepted: bool
