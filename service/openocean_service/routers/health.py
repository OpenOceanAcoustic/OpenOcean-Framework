from __future__ import annotations

from openocean_service.services.request_boundary import StructuredJsonRoute

from fastapi import APIRouter, Depends

from openocean_service.models.common import HealthResponse
from openocean_service.services.dependencies import engine_service
from openocean_service.services.engine_service import EngineService

router = APIRouter(route_class=StructuredJsonRoute, tags=["health"])


@router.get("/health", response_model=HealthResponse)
def health(service: EngineService = Depends(engine_service)) -> dict:
    return service.health()
