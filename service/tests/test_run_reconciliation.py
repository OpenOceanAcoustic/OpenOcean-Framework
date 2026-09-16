from unittest.mock import Mock
import json
import pytest
from openocean_service.adapters.app_host import AppHostError
from openocean_service.services.engine.runs import RunsService
from openocean_service.services.engine.transactions import SessionTransactions
from openocean_service.services.ops_service import OpsService, CleanupCandidate
from openocean_service.state.memory_store import FileBackedStateStore

@pytest.fixture
def service(service_config):
    store = FileBackedStateStore(service_config)
    store.create_session("session")
    run = store.create_run("run", "session")
    run.lifecycle = "reconciling"
    from openocean_service.models.run_observation import ReconciliationState
    run.reconciliation_state = ReconciliationState.REQUIRED
    store.save_run(run)
    session = store.get_session("session")
    session.active_run_id = "run"
    session.lifecycle = "reconciling"
    store.save_session(session)
    documents = Mock()
    documents._host_command.side_effect = AppHostError("lost", status={
        "code": "ProcessFailed", "field_path": "app_host.transport", "message": "lost"})
    return RunsService(config=service_config, events=Mock(), host_documents=documents,
                       logger=Mock(), store=store, transactions=SessionTransactions())


def test_observation_fault_preserves_binding_and_can_recover(service):
    first = service.get_run("run")
    assert first.lifecycle == "reconciling"
    assert first.confirmed_lifecycle is None
    assert first.connection_state == "unavailable"
    assert service.store.get_session("session").active_run_id == "run"
    service.host_documents._host_command.side_effect = None
    service.host_documents._host_command.return_value = {"result": {"run_id": "run", "lifecycle": "completed"}}
    final = service.reconcile_run("run")
    assert final.lifecycle == final.confirmed_lifecycle == "completed"
    assert final.connection_state == "healthy"
    assert final.reconciliation_state == "resolved"
    assert service.store.get_session("session").active_run_id == ""


def test_retries_are_bounded_and_operator_can_retry(service, monkeypatch):
    clock = [100.0]
    monkeypatch.setattr("openocean_service.services.engine.runs.time", lambda: clock[0])
    for attempt in range(5):
        result = service.get_run("run")
        assert result.reconciliation_attempts == attempt + 1
        clock[0] += 32
    assert result.reconciliation_state == "manual_required"
    calls = service.host_documents._host_command.call_count
    service.get_run("run")
    assert service.host_documents._host_command.call_count == calls
    service.reconcile_run("run")
    assert service.host_documents._host_command.call_count == calls + 1
    assert service.store.get_session("session").active_run_id == "run"


def test_old_uncertain_terminal_record_is_read_without_rewriting_then_backed_up(service):
    path = service.store.run_record_path("run")
    legacy = service.store.get_run("run").to_json()
    for name in ("reconciliation_state", "confirmed_lifecycle", "connection_state"):
        legacy.pop(name)
    legacy.update(lifecycle="failed", status={"reconciliation_required": True})
    service.store._write_json(path, legacy)
    before = path.read_bytes()
    restored = service.store.get_run("run")
    assert restored.needs_reconciliation
    assert restored.lifecycle == "reconciling"
    assert path.read_bytes() == before
    service.store.save_run(restored)
    assert json.loads(path.read_text())["format"] == "openocean.service_run.v2"
    assert "run_id" not in json.loads(path.read_text())
    assert json.loads((path.parent / '.legacy-v1' / path.name).read_text()) == legacy
    reopened = FileBackedStateStore(service.config)
    assert reopened.get_run("run").needs_reconciliation
    assert reopened.history_index.page()["runs"][0]["lifecycle"] == "reconciling"


def test_ops_age_does_not_manufacture_failure_or_delete_unknown_resources(service):
    engine = Mock(config=service.config, store=service.store, runs=service)
    ops = OpsService(engine)
    record = service.store.get_run("run")
    path = service.store.run_artifact_root("run")
    path.mkdir()
    (path / 'output').write_text('uncommitted')
    plan = [CleanupCandidate('run_artifact', path, 11, 'stale cleanup plan')]
    result = ops.reconcile_stuck_runs(dry_run=False, stuck_seconds=0)
    assert result['reconciled'] == []
    assert service.store.get_run("run").lifecycle == "reconciling"
    assert ops.cleanup_apply(plan)['deleted'] == []
    assert (path / 'output').read_text() == 'uncommitted'


def test_ops_keeps_long_running_host_confirmed_work_active(service):
    service.host_documents._host_command.side_effect = None
    service.host_documents._host_command.return_value = {'result': {'run_id': 'run', 'lifecycle': 'running'}}
    engine = Mock(config=service.config, store=service.store, runs=service)
    result = OpsService(engine).reconcile_stuck_runs(dry_run=False, stuck_seconds=0)
    assert result['reconciled'] == ['run']
    assert service.store.get_run('run').lifecycle == 'running'
    assert service.store.get_session('session').active_run_id == 'run'


@pytest.mark.parametrize('result', [{}, {'lifecycle': 'unknown'}, {'lifecycle': 'completed', 'run_id': 'another'}])
def test_invalid_observation_never_confirms_success(service, result):
    service.host_documents._host_command.side_effect = None
    service.host_documents._host_command.return_value = {'result': result}
    record = service.reconcile_run('run')
    assert record.needs_reconciliation
    assert record.confirmed_lifecycle is None
    assert service.store.get_session('session').active_run_id == 'run'


def test_legacy_uncertainty_blocks_admission_even_with_lost_session_binding(service):
    session = service.store.get_session("session")
    session.active_run_id = ""
    service.store.save_session(session)
    legacy = service.store.get_run("run").to_json()
    legacy.pop("reconciliation_state")
    legacy["lifecycle"] = "failed"
    legacy["status"] = {"reconciliation_required": True}
    path = service.config.runs_root / "run.json"
    path.write_text(json.dumps(legacy))
    service.store = FileBackedStateStore(service.config)
    service.host_documents._host_command.reset_mock()
    with pytest.raises(ValueError, match="unresolved historical"):
        service.start_run("session", "new", "workflow", False)
    service.host_documents._host_command.assert_not_called()
    assert json.loads(path.read_text())["lifecycle"] == "failed"  # read-only legacy adaptation


def test_confirmed_pausing_is_not_a_transport_fault_and_restores_ownership(service):
    session = service.store.get_session("session")
    session.active_run_id = ""
    service.store.save_session(session)
    service.host_documents._host_command.side_effect = None
    service.host_documents._host_command.return_value = {"result": {"run_id": "run", "lifecycle": "pausing"}}
    run = service.reconcile_run("run")
    assert run.confirmed_lifecycle == "pausing"
    assert run.reconciliation_state == "resolved"
    assert service.store.get_session("session").active_run_id == "run"
