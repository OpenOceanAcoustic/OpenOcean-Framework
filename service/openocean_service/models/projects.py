from __future__ import annotations

from typing import Any, Literal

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
    asset: "BlueprintAssetPayload"


class FunctionParameterModel(BaseModel):
    id: str = Field(min_length=1)
    direction: Literal["input", "output"] = "input"
    schema_id: str = Field(min_length=1)
    type_id: str = Field(min_length=1)
    required: bool = False
    default_value: Any | None = None


class FunctionSignatureModel(BaseModel):
    kind: Literal["none", "pure_function", "procedure", "event_handler"] = "none"
    signature_id: str = ""
    version: int = Field(default=1, ge=1)
    parameters: list[FunctionParameterModel] = Field(default_factory=list)


class StateCellModel(BaseModel):
    id: str = Field(min_length=1)
    schema_id: str = Field(min_length=1)
    type_id: str = Field(min_length=1)
    default_value: Any
    max_bytes: int = Field(default=1024 * 1024, ge=1, le=1024 * 1024)


class InterfaceMethodModel(BaseModel):
    method_id: str = Field(min_length=1)
    kind: Literal["function", "event"] = "function"
    signature: FunctionSignatureModel


class InterfaceBindingModel(BaseModel):
    interface_asset_id: str = Field(min_length=1)
    method_id: str = Field(min_length=1)
    implementation_asset_id: str = Field(min_length=1)


class BlueprintLanguageContractModel(BaseModel):
    callable: FunctionSignatureModel = Field(default_factory=FunctionSignatureModel)
    state_cells: list[StateCellModel] = Field(default_factory=list)
    interface_methods: list[InterfaceMethodModel] = Field(default_factory=list)
    interface_bindings: list[InterfaceBindingModel] = Field(default_factory=list)


class BlueprintAssetPayload(BaseModel):
    asset_id: str
    asset_type: Literal["workflow_blueprint", "function_blueprint", "blueprint_interface"]
    display_name: str
    document: dict[str, Any]
    language: BlueprintLanguageContractModel
    dependencies: list[dict[str, Any]] = Field(default_factory=list)


class CanvasViewportModel(BaseModel):
    x: float = 0.0
    y: float = 0.0
    zoom: float = Field(default=1.0, ge=0.05, le=8.0)


class ProjectAssetViewStateModel(BaseModel):
    viewport: CanvasViewportModel = Field(default_factory=CanvasViewportModel)
    collapsed_groups: list[str] = Field(default_factory=list)
    expanded_nodes: list[str] = Field(default_factory=list)
    selected_node_id: str = ""


class ProjectAssetViewStateResponse(BaseModel):
    ok: bool = True
    state: ProjectAssetViewStateModel


class CreateBlueprintAssetRequest(BaseModel):
    asset_id: str | None = None
    asset_type: str = Field(pattern="^(workflow_blueprint|function_blueprint|blueprint_interface)$")
    display_name: str = Field(min_length=1)
    relative_path: str | None = None
    language: BlueprintLanguageContractModel | None = None
    author: str = "fastapi"
    expected_sequence: int | None = Field(default=None, ge=0)


class UpdateBlueprintAssetRequest(BaseModel):
    display_name: str = Field(min_length=1)
    relative_path: str = Field(min_length=1)
    author: str = "fastapi"
    expected_revision: int | None = Field(default=None, ge=0)


class UpdateBlueprintLanguageRequest(BaseModel):
    language: BlueprintLanguageContractModel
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
