from __future__ import annotations

from fastapi import APIRouter, Depends

from openocean_service.models.runs import (
    EventsResponse,
    PauseRunRequest,
    ResumeRunRequest,
    RunRequest,
    RunResponse,
)
from openocean_service.services.dependencies import engine_service
from openocean_service.services.engine_service import EngineService
from openocean_service.state.memory_store import RunRecord

router = APIRouter(tags=["runs"])


def _run_response(record: RunRecord) -> dict:
    return {
        "ok": record.lifecycle == "completed",
        "run_id": record.run_id,
        "session_id": record.session_id,
        "lifecycle": record.lifecycle,
        "snapshot_path": record.snapshot_path,
        "report_path": record.report_path,
        "result": record.result,
        "status": record.status,
    }


@router.post("/sessions/{session_id}/runs", response_model=RunResponse, summary="Start an interactive run")
def start_run(
    session_id: str,
    request: RunRequest,
    service: EngineService = Depends(engine_service),
) -> dict:
    run = service.start_run(
        session_id,
        request.run_id,
        request.workflow_name,
        request.write_report,
    )
    response = _run_response(run)
    response["ok"] = True
    return response


@router.get("/runs/{run_id}", response_model=RunResponse, summary="Poll run status")
def get_run(run_id: str, service: EngineService = Depends(engine_service)) -> dict:
    return _run_response(service.get_run(run_id))


@router.post("/runs/{run_id}/pause", response_model=RunResponse, summary="Request cooperative pause")
def pause_run(
    run_id: str,
    request: PauseRunRequest,
    service: EngineService = Depends(engine_service),
) -> dict:
    return _run_response(service.request_pause(run_id, request.reason))


@router.post("/runs/{run_id}/cancel", response_model=RunResponse, summary="Request cooperative cancellation")
def cancel_run(run_id: str, service: EngineService = Depends(engine_service)) -> dict:
    return _run_response(service.request_cancel(run_id))


@router.post("/runs/{run_id}/resume", response_model=RunResponse, summary="Resume from paused RunSnapshot")
def resume_run(
    run_id: str,
    request: ResumeRunRequest,
    service: EngineService = Depends(engine_service),
) -> dict:
    response = _run_response(
        service.resume_run(
            run_id,
            request.run_id,
            request.workflow_name,
            request.write_report,
        )
    )
    response["ok"] = True
    return response


@router.get("/runs/{run_id}/events", response_model=EventsResponse, summary="Poll incremental run events")
def events_since(
    run_id: str,
    sequence: int = 0,
    service: EngineService = Depends(engine_service),
) -> dict:
    return service.events_since(run_id, sequence)
