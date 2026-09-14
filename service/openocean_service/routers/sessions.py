from __future__ import annotations

from openocean_service.services.request_boundary import StructuredJsonRoute

from fastapi import APIRouter, Depends

from openocean_service.models.sessions import (
    CreateSessionRequest,
    SessionListResponse,
    SessionResponse,
)
from openocean_service.services.dependencies import engine_service
from openocean_service.services.engine_service import EngineService
from openocean_service.state.memory_store import SessionRecord

router = APIRouter(route_class=StructuredJsonRoute, prefix="/sessions", tags=["sessions"])


def _session_response(record: SessionRecord) -> dict:
    return {
        "ok": True,
        "session_id": record.session_id,
        "graph_revision": record.graph_revision,
        "lifecycle": record.lifecycle,
        "active_run_id": record.active_run_id,
    }


@router.post("", response_model=SessionResponse, summary="Create a UI editing session")
def create_session(
    request: CreateSessionRequest,
    service: EngineService = Depends(engine_service),
) -> dict:
    return _session_response(service.create_session(request.session_id))


@router.get("", response_model=SessionListResponse, summary="List UI sessions")
def list_sessions(service: EngineService = Depends(engine_service)) -> dict:
    return {"ok": True, "sessions": [_session_response(item) for item in service.list_sessions()]}


@router.delete("/{session_id}", summary="Close a UI session")
def delete_session(session_id: str, service: EngineService = Depends(engine_service)) -> dict:
    service.delete_session(session_id)
    return {"ok": True, "session_id": session_id}
