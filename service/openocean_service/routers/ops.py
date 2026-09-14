from __future__ import annotations

from openocean_service.services.request_boundary import StructuredJsonRoute

from fastapi import APIRouter, Depends

from openocean_service.models.ops import (
    CleanupRequest,
    CleanupResponse,
    OpsConfigResponse,
    OpsHealthResponse,
    OpsRunsResponse,
    OpsResourcesResponse,
    OpsStateResponse,
    RecentLogsResponse,
    ReconcileRequest,
    ReconcileResponse,
)
from openocean_service.services.dependencies import engine_service
from openocean_service.services.engine_service import EngineService
from openocean_service.services.ops_service import OpsService

router = APIRouter(route_class=StructuredJsonRoute, prefix="/ops", tags=["ops"])


def ops_service(service: EngineService = Depends(engine_service)) -> OpsService:
    return OpsService(service)


@router.get("/health", response_model=OpsHealthResponse)
def health(service: OpsService = Depends(ops_service)) -> dict:
    return service.health()


@router.get("/config", response_model=OpsConfigResponse)
def config(service: OpsService = Depends(ops_service)) -> dict:
    return service.config_summary()


@router.get("/state", response_model=OpsStateResponse)
def state(service: OpsService = Depends(ops_service)) -> dict:
    return service.state_summary()


@router.get("/resources", response_model=OpsResourcesResponse)
def resources(service: OpsService = Depends(ops_service)) -> dict:
    return service.resource_status()


@router.get("/runs", response_model=OpsRunsResponse)
def runs(lifecycle: str | None = None, service: OpsService = Depends(ops_service)) -> dict:
    return service.list_runs(lifecycle)


@router.post("/runs/reconcile", response_model=ReconcileResponse)
def reconcile_runs(
    request: ReconcileRequest,
    service: OpsService = Depends(ops_service),
) -> dict:
    return service.reconcile_stuck_runs(
        dry_run=request.dry_run,
        stuck_seconds=request.stuck_seconds,
    )


@router.post("/cleanup/dry-run", response_model=CleanupResponse)
def cleanup_dry_run(
    request: CleanupRequest,
    service: OpsService = Depends(ops_service),
) -> dict:
    candidates = service.cleanup_plan(
        scenario_retention_seconds=request.scenario_retention_seconds,
        result_retention_seconds=request.result_retention_seconds,
        run_retention_seconds=request.run_retention_seconds,
    )
    return service.cleanup_response(candidates, dry_run=True)


@router.post("/cleanup/apply", response_model=CleanupResponse)
def cleanup_apply(
    request: CleanupRequest,
    service: OpsService = Depends(ops_service),
) -> dict:
    candidates = service.cleanup_plan(
        scenario_retention_seconds=request.scenario_retention_seconds,
        result_retention_seconds=request.result_retention_seconds,
        run_retention_seconds=request.run_retention_seconds,
    )
    return service.cleanup_response(candidates, dry_run=False)


@router.get("/logs/recent", response_model=RecentLogsResponse)
def recent_logs(limit: int = 100, service: OpsService = Depends(ops_service)) -> dict:
    return service.recent_logs(limit=limit)
