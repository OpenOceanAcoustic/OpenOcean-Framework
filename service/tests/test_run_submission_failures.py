"""Submission ownership regressions. Added for static review; execution deferred."""
from __future__ import annotations

from unittest.mock import Mock

import pytest

from openocean_service.adapters.app_host import AppHostError
from openocean_service.services.engine.runs import RunsService
from openocean_service.services.engine.transactions import SessionTransactions
from openocean_service.state.memory_store import FileBackedStateStore


@pytest.fixture
def submission_service(service_config):
    store = FileBackedStateStore(service_config)
    store.create_session("session")
    documents = Mock()
    documents._host_session_id.return_value = "host.session"
    documents._host_command.return_value = {}
    service = RunsService(
        config=service_config, events=Mock(), host_documents=documents,
        logger=Mock(), store=store, transactions=SessionTransactions(),
    )
    return service


def _prepare_resume(service):
    paused = service.store.create_run("paused", "session")
    paused.lifecycle = "paused"
    paused.snapshot_path = "paused-snapshot.json"
    service.store.save_run(paused)
    session = service.store.get_session("session")
    session.active_run_id = paused.run_id
    session.lifecycle = "paused"
    service.store.save_session(session)


def _invoke(service, kind):
    if kind == "start":
        return service.start_run("session", "new", "workflow", False)
    if kind == "debug":
        return service.start_debug_run("session", {"run_id": "new"})
    return service.resume_run("paused", "new", "workflow", False)


def _host_response(command):
    if command["command"] == "run_status":
        return {"result": {"lifecycle": "paused"}}
    return {}


def _assert_failed_submission(service, kind):
    failed = service.store.get_run("new")
    assert failed.lifecycle == "failed"
    assert failed.session_id == "session"
    session = service.store.get_session("session")
    assert session.active_run_id == ("paused" if kind == "resume" else "")
    if kind == "resume":
        assert service.store.get_run("paused").lifecycle == "paused"
        assert session.lifecycle == "paused"
    service.events.push.assert_not_called()
    service.logger.info.assert_not_called()
    assert not service.transactions._locks
    return failed


@pytest.mark.parametrize("kind", ["start", "debug", "resume"])
def test_setup_failure_marks_only_owned_record_failed(submission_service, kind):
    service = submission_service
    if kind == "resume":
        _prepare_resume(service)
    service.host_documents._host_command.side_effect = _host_response
    # The record is a sibling new.json, so this blocks artifact setup only.
    run_root = service.config.workspace_root / "service_state" / "runs" / "new"
    run_root.parent.mkdir(parents=True, exist_ok=True)
    run_root.write_text("setup conflict", encoding="utf-8")

    with pytest.raises(FileExistsError):
        _invoke(service, kind)

    failed = _assert_failed_submission(service, kind)
    assert failed.status["code"] == "RunSubmissionFailed"
    commands = [call.args[0]["command"]
                for call in service.host_documents._host_command.call_args_list]
    assert commands == (["run_status"] if kind == "resume" else [])


@pytest.mark.parametrize("kind", ["start", "debug", "resume"])
def test_host_failure_is_persisted_without_replay(submission_service, kind):
    service = submission_service
    if kind == "resume":
        _prepare_resume(service)
    failure = AppHostError("request rejected", status={"code": "InvalidArgument",
        "field_path": "graph", "message": "request rejected"})

    def host(command):
        if command["command"] == "run_status":
            return _host_response(command)
        raise failure

    service.host_documents._host_command.side_effect = host
    with pytest.raises(AppHostError) as raised:
        _invoke(service, kind)
    assert raised.value is failure

    failed = _assert_failed_submission(service, kind)
    assert not failed.needs_reconciliation
    assert not failed.status.get("reconciliation_required", False)
    assert failed.status["message"] == "request rejected"
    commands = [call.args[0]["command"]
                for call in service.host_documents._host_command.call_args_list]
    expected = {"start": "start_run", "debug": "start_debug_run", "resume": "resume_run"}[kind]
    assert commands == (["run_status", expected] if kind == "resume" else [expected])


def test_graph_sync_failure_closes_created_run(submission_service):
    service = submission_service
    service.host_documents._sync_graph_or_sample_to_host.side_effect = ValueError("invalid graph")
    with pytest.raises(ValueError, match="invalid graph"):
        _invoke(service, "start")
    _assert_failed_submission(service, "start")
    service.host_documents._host_command.assert_not_called()


@pytest.mark.parametrize("kind,observer", [("start", "events"), ("start", "logger"), ("resume", "events")])
def test_accepted_run_survives_observation_failure(submission_service, kind, observer):
    service = submission_service
    if kind == "resume":
        _prepare_resume(service)
    service.host_documents._host_command.side_effect = _host_response
    callback = service.events.push if observer == "events" else service.logger.info
    callback.side_effect = RuntimeError("observation unavailable")

    with pytest.raises(RuntimeError, match="observation unavailable"):
        _invoke(service, kind)

    run = service.store.get_run("new")
    assert run.lifecycle == "running"
    assert run.status is None
    assert service.store.get_session("session").active_run_id == "new"
    assert not service.transactions._locks


def test_resume_cannot_replace_another_active_binding(submission_service):
    service = submission_service
    _prepare_resume(service)
    service.store.create_run("other", "session")
    session = service.store.get_session("session")
    session.active_run_id = "other"
    session.lifecycle = "running"
    service.store.save_session(session)
    service.host_documents._host_command.side_effect = _host_response

    with pytest.raises(ValueError, match="another active run"):
        _invoke(service, "resume")

    assert service.store.get_session("session").active_run_id == "other"
    assert service.store.get_run("other").lifecycle == "running"
    with pytest.raises(KeyError):
        service.store.get_run("new")
    service.host_documents._host_command.assert_called_once_with(
        {"command": "run_status", "run_id": "paused"}
    )


def test_failure_persistence_error_keeps_original_diagnostic(submission_service, monkeypatch):
    service = submission_service
    failure = AppHostError("submission failed")
    service.host_documents._host_command.side_effect = failure
    monkeypatch.setattr(service.store, "save_run", Mock(side_effect=[None, OSError("disk full")]))

    with pytest.raises(AppHostError) as raised:
        _invoke(service, "start")

    assert raised.value is failure
    assert any("disk full" in note for note in failure.__notes__)
    assert service.store.get_session("session").active_run_id == ""
    assert not service.transactions._locks


@pytest.mark.parametrize("kind", ["start", "debug", "resume"])
def test_post_acceptance_persistence_error_is_not_submission_failure(
    submission_service, monkeypatch, kind,
):
    service = submission_service
    if kind == "resume":
        _prepare_resume(service)
    accepted = False
    save_run = service.store.save_run

    def host(command):
        nonlocal accepted
        if command["command"] == "run_status":
            return _host_response(command)
        accepted = True
        return {}

    def persist(run):
        if accepted:
            raise OSError("accepted record write unavailable")
        return save_run(run)

    service.host_documents._host_command.side_effect = host
    monkeypatch.setattr(service.store, "save_run", persist)
    with pytest.raises(OSError, match="accepted record write unavailable") as raised:
        _invoke(service, kind)

    assert accepted
    assert not getattr(raised.value, "__notes__", [])
    run = service.store.get_run("new")
    assert run.lifecycle == "running"
    assert run.status is None
    assert not service.transactions._locks


def test_observation_does_not_block_cancel_or_publish_out_of_order(submission_service):
    from concurrent.futures import ThreadPoolExecutor
    from threading import Event

    service = submission_service
    service.store.create_run("active", "session")
    entered, release, cancelled = Event(), Event(), Event()

    def host(command):
        if command["command"] == "request_cancel":
            cancelled.set()
            return {}
        entered.set()
        assert release.wait(2), "test observer was not released"
        return {"result": {"lifecycle": "cancelled"}}

    service.host_documents._host_command.side_effect = host
    with ThreadPoolExecutor(max_workers=2) as pool:
        poll = pool.submit(service.get_run, "active")
        try:
            assert entered.wait(1)
            cancel = pool.submit(service.request_cancel, "active")
            assert cancelled.wait(1), "slow status query held the session lane"
            assert cancel.result(timeout=1).lifecycle == "running"
            assert service.get_run("active").lifecycle == "running"
        finally:
            release.set()
        assert poll.result(timeout=1).lifecycle == "cancelled"
    assert not service._observations
    assert not service.transactions._locks
    assert sum(call.args[0]["command"] == "run_status"
               for call in service.host_documents._host_command.call_args_list) == 1


def test_submission_timeout_reserves_binding_for_reconciliation(submission_service):
    service = submission_service
    service.host_documents._host_command.side_effect = AppHostError(
        "response timed out", status={"code": "DeadlineExceeded",
        "field_path": "app_host.response", "request_id": "request-1"})
    with pytest.raises(AppHostError):
        _invoke(service, "start")
    assert service.store.get_run("new").lifecycle == "reconciling"
    assert service.store.get_run("new").status["request_id"] == "request-1"
    assert service.store.get_session("session").active_run_id == "new"
    with pytest.raises(ValueError, match="active run"):
        service.start_run("session", "duplicate", "workflow", False)
    service.host_documents._host_command.assert_called_once()


def test_status_timeout_is_not_run_failure(submission_service):
    service = submission_service
    service.store.create_run("active", "session")
    service.host_documents._host_command.side_effect = AppHostError(
        "response timed out", status={"code": "DeadlineExceeded", "field_path": "app_host.response"})
    assert service.get_run("active").lifecycle == "running"
    assert service.store.get_run("active").status is None


def test_submission_identity_must_persist_before_sending(submission_service, monkeypatch):
    service = submission_service
    monkeypatch.setattr(service.store, "save_run", Mock(side_effect=OSError("disk full")))
    with pytest.raises(OSError, match="disk full"):
        _invoke(service, "start")
    service.host_documents._host_command.assert_not_called()
