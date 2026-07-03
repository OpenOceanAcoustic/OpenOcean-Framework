from __future__ import annotations

from pydantic import BaseModel


class FileContentResponse(BaseModel):
    ok: bool = True
    path: str
    content: str
