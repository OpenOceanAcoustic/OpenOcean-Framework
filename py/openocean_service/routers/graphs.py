from __future__ import annotations

from fastapi import APIRouter, Depends

from openocean_service.models.graphs import (
    GraphPatchRequest,
    GraphResponse,
    LoadInstalledSampleRequest,
    SetGraphRequest,
    ValidateGraphResponse,
)
from openocean_service.models.sessions import SessionResponse
from openocean_service.routers.sessions import _session_response
from openocean_service.services.dependencies import engine_service
from openocean_service.services.engine_service import EngineService

router = APIRouter(prefix="/sessions/{session_id}/graph", tags=["graphs"])


@router.put("", response_model=SessionResponse, summary="Replace session graph JSON")
def set_graph(
    session_id: str,
    request: SetGraphRequest,
    service: EngineService = Depends(engine_service),
) -> dict:
    return _session_response(service.set_graph(session_id, request.graph_json))


@router.get("", response_model=GraphResponse, summary="Export session graph JSON")
def get_graph(session_id: str, service: EngineService = Depends(engine_service)) -> dict:
    return service.get_graph(session_id)


@router.patch("", response_model=SessionResponse, summary="Apply graph patch operations")
def apply_graph_patch(
    session_id: str,
    request: GraphPatchRequest,
    service: EngineService = Depends(engine_service),
) -> dict:
    return _session_response(service.apply_graph_patch(session_id, request.operations))


@router.post("/load-installed-sample", response_model=SessionResponse, summary="Load installed plugin sample")
def load_installed_sample(
    session_id: str,
    request: LoadInstalledSampleRequest,
    service: EngineService = Depends(engine_service),
) -> dict:
    return _session_response(
        service.load_installed_sample(
            session_id,
            request.plugin_id,
            request.plugin_version,
            request.node_id,
        )
    )


@router.post("/validate", response_model=ValidateGraphResponse, summary="Validate graph through Runner compile path")
def validate_graph(session_id: str, service: EngineService = Depends(engine_service)) -> dict:
    result = service.validate_graph(session_id)
    return {
        "ok": bool(result.get("validation_ok", result.get("ok", False))),
        "result": result.get("result", result),
    }
