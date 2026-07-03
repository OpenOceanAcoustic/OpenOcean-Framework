from __future__ import annotations

from pydantic import BaseModel


class CreateSessionRequest(BaseModel):
    session_id: str | None = None


class SessionResponse(BaseModel):
    ok: bool = True
    session_id: str
    graph_revision: int = 0
    lifecycle: str = "idle"
    active_run_id: str = ""


class SessionListResponse(BaseModel):
    ok: bool = True
    sessions: list[SessionResponse]
