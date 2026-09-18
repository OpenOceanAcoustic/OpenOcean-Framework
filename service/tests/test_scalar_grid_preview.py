"""Snapshot preview isolation regressions; execution deferred by user."""
import hashlib
import json
from pathlib import Path
from types import SimpleNamespace
import pytest
from openocean_service.services.engine.observation import ObservationService


def setup_preview(tmp_path: Path):
    payload = b'{"format":"openocean.scalar-grid.v1","values":[1]}'
    digest = hashlib.sha256(payload).hexdigest()
    snapshot_path = tmp_path / "run.snapshot.json"
    preview_root = tmp_path / "run.snapshot.json.previews"
    preview_root.mkdir()
    artifact = preview_root / (digest + ".json")
    artifact.write_bytes(payload)
    snapshot = {"metadata": {"run_id": "run"}, "outputs": [{"id": "node.result",
        "content_type": "application/vnd.openocean.scalar-grid+json",
        "size_bytes": len(payload), "artifact_uri": "openocean-preview://sha256/" + digest}]}
    snapshot_path.write_text(json.dumps(snapshot))
    service = ObservationService(config=SimpleNamespace(workspace_root=tmp_path), events=None,
        host_documents=None, store=SimpleNamespace(get_run=lambda run: SimpleNamespace(snapshot_path=str(snapshot_path))))
    return service, artifact, snapshot_path, snapshot


def test_read_only_snapshot_owned_preview_and_reject_content_mutation(tmp_path):
    service, artifact, _, _ = setup_preview(tmp_path)
    assert service.read_preview("run", "node.result")[1]["format"] == "openocean.scalar-grid.v1"
    with pytest.raises(ValueError, match="absent"):
        service.read_preview("run", "../other")
    with pytest.raises(ValueError, match="identity"):
        service.read_preview("another-run", "node.result")
    artifact.write_bytes(artifact.read_bytes().replace(b'[1]', b'[2]'))
    with pytest.raises(ValueError, match="digest"):
        service.read_preview("run", "node.result")


def test_reject_plugin_supplied_file_paths_and_ambiguous_output(tmp_path):
    service, _, snapshot_path, snapshot = setup_preview(tmp_path)
    snapshot["outputs"][0]["artifact_uri"] = "file:///etc/passwd"
    snapshot_path.write_text(json.dumps(snapshot))
    with pytest.raises(ValueError, match="supported"):
        service.read_preview("run", "node.result")
    snapshot["outputs"].append(snapshot["outputs"][0])
    snapshot_path.write_text(json.dumps(snapshot))
    with pytest.raises(ValueError, match="ambiguous"):
        service.read_preview("run", "node.result")


def test_large_scalar_grid_is_sampled_below_the_two_mib_response_budget():
    width, height = 500, 500
    payload = {
        "format": "openocean.scalar-grid.v1",
        "x": {"values": list(range(width)), "label": "x", "unit": "m"},
        "y": {"values": list(range(height)), "label": "y", "unit": "m"},
        "value": {"label": "value", "unit": "dB", "reference": "1 uPa"},
        "values": [index / 7 for index in range(width * height)],
        "valid": [True] * (width * height),
    }

    bounded = ObservationService._bounded_scalar_grid_preview(payload)
    encoded = json.dumps(bounded, ensure_ascii=False).encode("utf-8")
    assert len(encoded) < 2 * 1024 * 1024
    assert bounded["preview"]["sampled"] is True
    assert bounded["preview"]["original_shape"] == [height, width]
    assert len(bounded["values"]) == len(bounded["x"]["values"]) * len(bounded["y"]["values"])
