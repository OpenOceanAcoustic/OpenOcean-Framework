from __future__ import annotations

from typing import Any

from pydantic import BaseModel, ConfigDict, Field


class CreateProjectRequest(BaseModel):
    model_config = ConfigDict(json_schema_extra={"example": {"project_root": "projects/demo", "name": "demo"}})
    project_root: str = Field(description="Project directory path passed to the C++ project store.")
    name: str = Field(description="Portable project name used by the manifest filename.")


class OpenProjectRequest(BaseModel):
    project_root: str
    mode: str = Field(default="read_write", pattern="^(read_write|read_only)$")


class ProjectResponse(BaseModel):
    ok: bool = True
    project: dict[str, Any]


class AssetListResponse(BaseModel):
    ok: bool = True
    assets: list[dict[str, Any]]


class BlueprintTransactionRequest(BaseModel):
    transaction: dict[str, Any] = Field(description="C++ BlueprintTransaction command envelope.")


class AuthorRequest(BaseModel):
    author: str = "fastapi"


class TransactionResponse(BaseModel):
    ok: bool = True
    transaction: dict[str, Any]


class TransactionHistoryResponse(BaseModel):
    ok: bool = True
    transactions: list[dict[str, Any]]


class AssetBindingRequest(BaseModel):
    project_id: str
    asset_id: str


class RecoveryListResponse(BaseModel):
    ok: bool = True
    candidates: list[dict[str, Any]]


class AssetDiffRequest(BaseModel):
    before_asset_id: str
    after_asset_id: str


class AssetDiffResponse(BaseModel):
    ok: bool = True
    entries: list[dict[str, Any]]

