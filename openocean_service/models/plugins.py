from __future__ import annotations

from pydantic import BaseModel


class InstallPluginRequest(BaseModel):
    apkg_path: str


class PluginEntry(BaseModel):
    plugin_id: str
    plugin_version: str
    abi_version: str = ""
    package_digest: str = ""
    install_root: str = ""
    generation: int = 1


class PluginListResponse(BaseModel):
    ok: bool
    packages: list[PluginEntry]
    package_count: int


class PluginInstallResponse(BaseModel):
    ok: bool
    plugin_id: str
    plugin_version: str
    abi_version: str = ""
    install_root: str = ""
    generation: int = 0
