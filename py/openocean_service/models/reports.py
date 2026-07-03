from __future__ import annotations

from pydantic import BaseModel, Field


class FileContentResponse(BaseModel):
    ok: bool = Field(default=True, description="True when file content was read.")
    path: str = Field(description="Resolved artifact path inside the configured workspace.")
    content: str = Field(description="Snapshot JSON or HTML report content.")
