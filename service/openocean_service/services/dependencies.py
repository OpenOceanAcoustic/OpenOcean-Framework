from __future__ import annotations

from fastapi import Request

from openocean_service.services.engine_service import EngineService


def engine_service(request: Request) -> EngineService:
    return request.app.state.engine_service
