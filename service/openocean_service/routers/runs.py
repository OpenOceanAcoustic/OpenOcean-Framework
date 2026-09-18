from __future__ import annotations

from openocean_service.services.request_boundary import StructuredJsonRoute

from fastapi import APIRouter, Depends, Query

from openocean_service.models.runs import (
    EventsResponse,
    PauseRunRequest,
    ResumeRunRequest,
    RunRequest,
    RunResponse,
    SimulationEventRequest,
    SimulationStatusResponse,
    DebugRunRequest,
    DebugBreakpointsRequest,
    DebugWatchesRequest,
    DebugStatusResponse,
    TraceEventsResponse,
    TraceSummaryResponse,
)
from openocean_service.services.dependencies import engine_service
from openocean_service.services.engine_service import EngineService
from openocean_service.state.memory_store import RunRecord

router = APIRouter(route_class=StructuredJsonRoute, tags=["runs"])


def _run_response(record: RunRecord) -> dict:
    return {
        "ok": not record.needs_reconciliation and record.lifecycle in {"completed", "completed_with_recovery"},
        "run_id": record.run_id,
        "session_id": record.session_id,
        "lifecycle": record.lifecycle,
        "snapshot_path": record.snapshot_path,
        "report_path": record.report_path,
        "result": record.result,
        "status": record.status,
        "confirmed_lifecycle": record.confirmed_lifecycle,
        "connection_state": record.connection_state,
        "reconciliation_state": record.reconciliation_state,
        "reconciliation_attempts": record.reconciliation_attempts,
        "observation_error": record.observation_error,
        "request_id": record.request_id,
        "host_generation": record.host_generation,
        "command_receipt": record.command_receipt,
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
        request.write_trace,
        request.external_event_mode,
        request.external_event_log,
        request.checkpoint,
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
    sequence: int = Query(default=0, ge=0),
    limit: int = Query(default=500, ge=1, le=1000),
    service: EngineService = Depends(engine_service),
) -> dict:
    return service.events_since(run_id, sequence, limit)


@router.get(
    "/runs/{run_id}/trace/summary",
    response_model=TraceSummaryResponse,
    summary="Read finalized run-owned Trace summary",
)
def trace_summary(
    run_id: str,
    service: EngineService = Depends(engine_service),
) -> dict:
    return service.trace_summary(run_id)


@router.get(
    "/runs/{run_id}/trace",
    response_model=TraceEventsResponse,
    summary="Read a bounded page from a finalized run-owned Trace",
)
def trace_events(
    run_id: str,
    after_sequence: int = Query(default=0, ge=0),
    limit: int = Query(default=500, ge=1, le=1000),
    channels: list[str] | None = Query(default=None),
    node_id: str = "",
    event_name: str = "",
    service: EngineService = Depends(engine_service),
) -> dict:
    return service.trace_events(
        run_id,
        after_sequence=after_sequence,
        limit=limit,
        channels=channels or [],
        node_id=node_id,
        event_name=event_name,
    )


@router.post("/runs/{run_id}/simulation/events", summary="Submit a bounded external simulation event")
def submit_simulation_event(
    run_id: str,
    request: SimulationEventRequest,
    service: EngineService = Depends(engine_service),
) -> dict:
    return service.submit_external_event(run_id, request.model_dump())


@router.post("/runs/{run_id}/simulation/close", summary="Close external simulation input")
def close_simulation_input(
    run_id: str, service: EngineService = Depends(engine_service)
) -> dict:
    return service.close_external_event_input(run_id)


@router.get(
    "/runs/{run_id}/simulation",
    response_model=SimulationStatusResponse,
    summary="Read simulation scheduler status",
)
def get_simulation_status(
    run_id: str, service: EngineService = Depends(engine_service)
) -> dict:
    return service.simulation_status(run_id)


@router.post("/sessions/{session_id}/debug-runs", response_model=DebugStatusResponse,
             summary="Start a run-scoped Blueprint debug session")
def start_debug_run(session_id: str, request: DebugRunRequest,
                    service: EngineService = Depends(engine_service)) -> dict:
    return service.start_debug_run(session_id, request.model_dump())


@router.get("/debug/{debug_session_id}", response_model=DebugStatusResponse,
            summary="Read debugger state")
def debug_status(debug_session_id: str,
                 service: EngineService = Depends(engine_service)) -> dict:
    return service.debug_command(debug_session_id, "debug_status")


@router.put("/debug/{debug_session_id}/breakpoints", response_model=DebugStatusResponse)
def set_debug_breakpoints(debug_session_id: str, request: DebugBreakpointsRequest,
                          service: EngineService = Depends(engine_service)) -> dict:
    return service.debug_command(debug_session_id, "set_debug_breakpoints", request.model_dump())


@router.put("/debug/{debug_session_id}/watches", response_model=DebugStatusResponse)
def set_debug_watches(debug_session_id: str, request: DebugWatchesRequest,
                      service: EngineService = Depends(engine_service)) -> dict:
    return service.debug_command(debug_session_id, "set_debug_watches", request.model_dump())


def _debug_action(debug_session_id: str, command: str, service: EngineService) -> dict:
    return service.debug_command(debug_session_id, command)


@router.post("/debug/{debug_session_id}/continue", response_model=DebugStatusResponse)
def debug_continue(debug_session_id: str, service: EngineService = Depends(engine_service)) -> dict:
    return _debug_action(debug_session_id, "debug_continue", service)


@router.post("/debug/{debug_session_id}/step-into", response_model=DebugStatusResponse)
def debug_step_into(debug_session_id: str, service: EngineService = Depends(engine_service)) -> dict:
    return _debug_action(debug_session_id, "debug_step_into", service)


@router.post("/debug/{debug_session_id}/step-over", response_model=DebugStatusResponse)
def debug_step_over(debug_session_id: str, service: EngineService = Depends(engine_service)) -> dict:
    return _debug_action(debug_session_id, "debug_step_over", service)


@router.post("/debug/{debug_session_id}/step-event", response_model=DebugStatusResponse)
def debug_step_event(debug_session_id: str, service: EngineService = Depends(engine_service)) -> dict:
    return _debug_action(debug_session_id, "debug_step_event", service)


@router.get("/debug/{debug_session_id}/call-stack", response_model=DebugStatusResponse)
def debug_call_stack(debug_session_id: str, service: EngineService = Depends(engine_service)) -> dict:
    return _debug_action(debug_session_id, "debug_call_stack", service)


@router.get("/debug/{debug_session_id}/watch-values", response_model=DebugStatusResponse)
def debug_watch_values(debug_session_id: str, service: EngineService = Depends(engine_service)) -> dict:
    return _debug_action(debug_session_id, "debug_watch_values", service)


@router.delete("/debug/{debug_session_id}", response_model=DebugStatusResponse)
def close_debug_session(debug_session_id: str, service: EngineService = Depends(engine_service)) -> dict:
    return _debug_action(debug_session_id, "close_debug_session", service)
