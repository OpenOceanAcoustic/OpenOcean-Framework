from __future__ import annotations

from fastapi import APIRouter, Depends

from openocean_service.models.common import HealthResponse
from openocean_service.services.dependencies import engine_service
from openocean_service.services.engine_service import EngineService

router = APIRouter(tags=["health"])


@router.get("/health", response_model=HealthResponse)
def health(service: EngineService = Depends(engine_service)) -> dict:
    return service.health()
