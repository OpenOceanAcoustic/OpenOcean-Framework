from __future__ import annotations

from fastapi import APIRouter, Depends

from openocean_service.models.graphs import NodeTemplatesResponse
from openocean_service.services.dependencies import engine_service
from openocean_service.services.engine_service import EngineService

router = APIRouter(prefix="/blueprint", tags=["blueprint"])


@router.get(
    "/node-templates",
    response_model=NodeTemplatesResponse,
    summary="List backend-declared Blueprint node templates and field sockets",
)
def list_node_templates(service: EngineService = Depends(engine_service)) -> dict:
    return service.list_blueprint_node_templates()
