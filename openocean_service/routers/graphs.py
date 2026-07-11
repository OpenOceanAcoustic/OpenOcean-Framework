from __future__ import annotations

from fastapi import APIRouter, Depends

from openocean_service.models.graphs import (
    BlueprintDocumentResponse,
    GraphMutationResponse,
    GraphPatchRequest,
    GraphResponse,
    LoadInstalledSampleRequest,
    SetGraphRequest,
    SetBlueprintDocumentRequest,
    SocketControlRequest,
    SocketSinkRequest,
    ValidateGraphResponse,
)
from openocean_service.models.sessions import SessionResponse
from openocean_service.routers.sessions import _session_response
from openocean_service.services.dependencies import engine_service
from openocean_service.services.engine_service import EngineService

router = APIRouter(prefix="/sessions/{session_id}/graph", tags=["graphs"])
document_router = APIRouter(prefix="/sessions/{session_id}/blueprint", tags=["blueprints"])


@document_router.put("", response_model=BlueprintDocumentResponse, summary="Replace canonical Blueprint document")
def set_blueprint_document(
    session_id: str,
    request: SetBlueprintDocumentRequest,
    service: EngineService = Depends(engine_service),
) -> dict:
    return service.set_blueprint_document(session_id, request.blueprint_document_json)


@document_router.get("", response_model=BlueprintDocumentResponse, summary="Export canonical Blueprint document")
def get_blueprint_document(
    session_id: str,
    service: EngineService = Depends(engine_service),
) -> dict:
    return service.get_blueprint_document(session_id)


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
    return _session_response(
        service.apply_graph_patch(session_id, request.operations, request.expected_revision)
    )


@router.post("/socket-control", response_model=GraphMutationResponse, summary="Create a value control for a field socket")
def create_socket_control(
    session_id: str,
    request: SocketControlRequest,
    service: EngineService = Depends(engine_service),
) -> dict:
    return service.create_socket_control(
        session_id,
        request.target_node_id,
        request.target_pin_id,
        request.target_field,
        request.control_kind,
        request.value,
    )


@router.post("/socket-sink", response_model=GraphMutationResponse, summary="Create a sink for an output field socket")
def create_socket_sink(
    session_id: str,
    request: SocketSinkRequest,
    service: EngineService = Depends(engine_service),
) -> dict:
    return service.create_socket_sink(
        session_id,
        request.source_node_id,
        request.source_pin_id,
        request.source_field,
        request.sink_kind,
        request.path,
    )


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
