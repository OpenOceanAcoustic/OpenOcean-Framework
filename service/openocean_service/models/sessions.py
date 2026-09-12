from __future__ import annotations

from pydantic import BaseModel, ConfigDict, Field


class CreateSessionRequest(BaseModel):
    model_config = ConfigDict(json_schema_extra={"example": {"session_id": "ui.session.1"}})

    session_id: str | None = Field(default=None, description="Optional stable UI session id.")


class SessionResponse(BaseModel):
    model_config = ConfigDict(
        json_schema_extra={
            "example": {
                "ok": True,
                "session_id": "ui.session.1",
                "graph_revision": 2,
                "lifecycle": "idle",
                "active_run_id": "",
            }
        }
    )

    ok: bool = Field(default=True, description="True when the session operation succeeded.")
    session_id: str = Field(description="Session id used by UI graph editing calls.")
    graph_revision: int = Field(default=0, description="Monotonic graph revision within the session.")
    lifecycle: str = Field(default="idle", description="Session lifecycle state.")
    active_run_id: str = Field(default="", description="Run id currently attached to this session, if any.")


class SessionListResponse(BaseModel):
    ok: bool = Field(default=True, description="True when sessions were listed.")
    sessions: list[SessionResponse] = Field(description="Known service sessions.")
