from __future__ import annotations
import json

from pydantic import BaseModel, Field, computed_field


class FileContentResponse(BaseModel):
    ok: bool = Field(default=True, description="True when file content was read.")
    path: str = Field(description="Resolved artifact path inside the configured workspace.")
    content: str = Field(description="Snapshot JSON or HTML report content.")


class StructuredContentResponse(BaseModel):
    ok: bool = True
    path: str
    data: dict

    @computed_field(deprecated=True)
    @property
    def content(self) -> str:
        return json.dumps(self.data, ensure_ascii=False, allow_nan=False, separators=(",", ":"))
