from __future__ import annotations

from openocean_service.services.request_boundary import StructuredJsonRoute

from fastapi import APIRouter, Depends, Query

from openocean_service.models.graphs import AdapterRecommendationsResponse, NodeTemplatesResponse
from openocean_service.services.dependencies import engine_service
from openocean_service.services.engine_service import EngineService

router = APIRouter(route_class=StructuredJsonRoute, prefix="/blueprint", tags=["blueprint"])


@router.get(
    "/node-templates",
    response_model=NodeTemplatesResponse,
    summary="List backend-declared Blueprint node templates and field sockets",
)
def list_node_templates(service: EngineService = Depends(engine_service)) -> dict:
    return service.list_blueprint_node_templates()


@router.get(
    "/adapter-recommendations",
    response_model=AdapterRecommendationsResponse,
    summary="Recommend explicit installed adapter nodes for two schema contracts",
)
def recommend_adapters(
    source_schema_id: str = Query(min_length=1),
    target_schema_id: str = Query(min_length=1),
    service: EngineService = Depends(engine_service),
) -> dict:
    return service.recommend_adapters(source_schema_id, target_schema_id)
