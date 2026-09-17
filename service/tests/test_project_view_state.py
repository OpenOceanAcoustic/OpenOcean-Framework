from __future__ import annotations

from openocean_service.services.engine_service import EngineService


class _Adapter:
    pass


def test_project_asset_view_state_is_separate_and_atomically_persisted(service_config) -> None:
    service = EngineService(service_config, adapter=_Adapter())
    expected = {
        "viewport": {"x": 12.5, "y": -8.0, "zoom": 0.75},
        "collapsed_groups": ["inputs"],
        "expanded_nodes": ["node-7"],
        "selected_node_id": "node-7",
    }

    assert service.get_project_asset_view_state("project-a", "asset-a")["state"]["viewport"]["zoom"] == 1.0
    assert service.put_project_asset_view_state("project-a", "asset-a", expected)["state"] == expected
    assert service.get_project_asset_view_state("project-a", "asset-a")["state"] == expected
    assert service.get_project_asset_view_state("project-a", "asset-b")["state"] != expected

    state_path = service._project_view_state_path("project-a")
    assert state_path.is_file()
    assert not state_path.with_suffix(".tmp").exists()
    assert service_config.workspace_root / ".openocean" / "studio-view-state" in state_path.parents
