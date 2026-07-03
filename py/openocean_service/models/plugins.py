from __future__ import annotations

from pydantic import BaseModel, Field


class InstallPluginRequest(BaseModel):
    apkg_path: str = Field(description="Absolute or service-accepted path to a local .apkg directory package.")


class PluginEntry(BaseModel):
    plugin_id: str = Field(description="Installed plugin id.")
    plugin_version: str = Field(description="Installed plugin version.")
    abi_version: str = Field(default="", description="Plugin ABI version.")
    package_digest: str = Field(default="", description="Installed package digest.")
    install_root: str = Field(default="", description="Plugin install root.")
    generation: int = Field(default=1, description="Registry generation.")


class PluginListResponse(BaseModel):
    ok: bool = Field(description="True when plugin listing succeeded.")
    packages: list[PluginEntry] = Field(description="Installed plugin packages.")
    package_count: int = Field(description="Number of installed packages.")


class PluginInstallResponse(BaseModel):
    ok: bool = Field(description="True when plugin installation succeeded.")
    plugin_id: str = Field(description="Installed plugin id.")
    plugin_version: str = Field(description="Installed plugin version.")
    abi_version: str = Field(default="", description="Plugin ABI version.")
    install_root: str = Field(default="", description="Install root.")
    generation: int = Field(default=0, description="Registry generation after install.")
