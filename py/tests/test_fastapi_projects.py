from __future__ import annotations


def test_fastapi_project_asset_transaction_chain_uses_cpp_fact_source(client, service_config) -> None:
    created = client.post(
        "/projects",
        json={"project_root": "projects/demo", "name": "demo"},
    )
    assert created.status_code == 200, created.text
    project_id = created.json()["project"]["project_id"]

    session = client.post("/sessions", json={"session_id": "project.session"})
    assert session.status_code == 200, session.text
    graph_response = client.get("/sessions/project.session/graph")
    assert graph_response.status_code == 200, graph_response.text
    graph = graph_response.json()["graph_json"]
    graph["id"] = "fastapi.project.graph"
    set_graph = client.put("/sessions/project.session/graph", json={"graph_json": graph})
    assert set_graph.status_code == 200, set_graph.text
    document_response = client.get("/sessions/project.session/blueprint")
    assert document_response.status_code == 200, document_response.text
    document = document_response.json()["blueprint_document_json"]
    asset_id = "22222222-2222-4222-8222-222222222222"
    asset = {
        "format": "openocean.blueprint_asset",
        "format_version": 1,
        "asset_id": asset_id,
        "asset_type": "blueprint",
        "display_name": "Main",
        "document": document,
        "dependencies": [],
    }
    transaction = client.post(
        f"/projects/{project_id}/transactions",
        json={
            "transaction": {
                "transaction_id": "33333333-3333-4333-8333-333333333333",
                "author": "pytest",
                "expected_sequence": 0,
                "commands": [
                    {
                        "kind": "create",
                        "asset_id": asset_id,
                        "relative_path": "Assets/Blueprints/main.oobp.json",
                        "asset": asset,
                    }
                ],
            }
        },
    )
    assert transaction.status_code == 200, transaction.text
    assert transaction.json()["transaction"]["sequence"] == 1

    assets = client.get(f"/projects/{project_id}/assets")
    assert assets.status_code == 200, assets.text
    assert assets.json()["assets"][0]["asset_id"] == asset_id
    bound = client.put(
        "/sessions/project.session/asset-binding",
        json={"project_id": project_id, "asset_id": asset_id},
    )
    assert bound.status_code == 200, bound.text
    history = client.get(f"/projects/{project_id}/transactions")
    assert history.status_code == 200, history.text
    assert len(history.json()["transactions"]) == 1
    checkpoint = client.post(f"/projects/{project_id}/checkpoint")
    assert checkpoint.status_code == 200, checkpoint.text
    empty_trash = client.delete(f"/projects/{project_id}/trash")
    assert empty_trash.status_code == 200, empty_trash.text
    assert empty_trash.json()["purged_count"] == 0

    assert (service_config.workspace_root / "projects/demo/demo.ooproject.json").is_file()
    assert (service_config.workspace_root / "projects/demo/.openocean/journal").is_dir()
