from __future__ import annotations

from typing import Any

from pydantic import field_validator, BaseModel, ConfigDict, Field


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


class AssetResponse(BaseModel):
    ok: bool = True
    asset: dict[str, Any]


class CreateBlueprintAssetRequest(BaseModel):
    asset_id: str | None = None
    asset_type: str = Field(pattern="^(workflow_blueprint|function_blueprint|blueprint_interface)$")
    display_name: str = Field(min_length=1)
    relative_path: str | None = None
    language: dict[str, Any] | None = None
    author: str = "fastapi"
    expected_sequence: int | None = Field(default=None, ge=0)


class UpdateBlueprintAssetRequest(BaseModel):
    display_name: str = Field(min_length=1)
    relative_path: str = Field(min_length=1)
    author: str = "fastapi"
    expected_revision: int | None = Field(default=None, ge=0)


class UpdateBlueprintLanguageRequest(BaseModel):
    language: dict[str, Any]
    author: str = "fastapi"
    expected_revision: int | None = Field(default=None, ge=0)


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


class DeriveCompositeRequest(BaseModel):
    plugin_id: str = Field(min_length=1)
    plugin_version: str = ""
    relative_asset_root: str = ""
    author: str = "fastapi"


class CompositeDerivationResponse(BaseModel):
    ok: bool = True
    derivation: dict[str, Any] = Field(
        description="Project transaction and immutable source provenance returned by the Engine."
    )


from .structured import StructuredRequest, validate_path

class CompositePortBinding(StructuredRequest):
    legacy_paths = {"field_path": "path"}
    public_pin_id: str
    direction: str
    kind: str
    schema_id: str = ""
    type_id: str = ""
    internal_asset_id: str
    internal_node_id: str
    internal_pin_id: str
    path: list[str | int] = Field(default_factory=list)
    _path = field_validator('path', mode='before')(validate_path)

class BuildCompositeRequest(BaseModel):
    source_plugin_id: str = ""
    source_plugin_version: str = ""
    project_root_asset_id: str = ""
    plugin_id: str = Field(min_length=1)
    plugin_version: str = Field(min_length=1)
    display_name: str = Field(min_length=1)
    output_path: str = Field(min_length=1)
    bundle_dependencies: bool = False
    public_bindings: list[CompositePortBinding] = Field(default_factory=list)


class CompositeBuildResponse(BaseModel):
    ok: bool = True
    build: dict[str, Any] = Field(
        description="Official Builder output and static APKG certification report."
    )
