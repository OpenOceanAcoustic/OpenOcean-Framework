"""Native receipt regressions, isolated workspaces and no model execution."""
import json
from pathlib import Path
import pytest
from openocean_service.adapters.interactive_app_host import InteractiveAppHostAdapter
from openocean_service.adapters.app_host import AppHostError


def test_duplicate_identity_is_never_replayed_even_after_restart(service_config):
    adapter = InteractiveAppHostAdapter(service_config)
    request = {'command': 'create_session', 'session_id': 'receipt-session', 'id': 'fixed-request'}
    try:
        original = adapter.command(request)
        first = adapter.command({'command': 'command_receipt', 'request_id': 'fixed-request'})
        assert first['state'] == 'completed' and first['response_ok']
        assert first['command'] == 'create_session'
        retained = adapter.command({'command': 'command_receipt_result', 'request_id': request['id']})
        assert retained['response']['result'] == original
        assert first['durability'] == 'durable'
        with pytest.raises(AppHostError):
            adapter.command(request)
        with pytest.raises(AppHostError):
            adapter.command({**request, 'session_id': 'different-session'})
        adapter._process.kill()
        adapter._process.wait(timeout=3)
        receipt = adapter.command({'command': 'command_receipt', 'request_id': 'fixed-request'})
        assert receipt['state'] == 'completed'
        assert adapter.command({'command': 'command_receipt_result', 'request_id': request['id']}) == retained
        assert receipt['host_generation'] == first['host_generation']
        assert receipt['observed_generation'] != first['observed_generation']
        with pytest.raises(AppHostError):
            adapter.command(request)
        sessions = adapter.command({'command': 'list_sessions'})
        assert 'receipt-session' not in json.dumps(sessions)
        assert 'different-session' not in json.dumps(sessions)
    finally:
        adapter.close()


def test_incomplete_claim_survives_restart_without_reexecution(service_config):
    adapter = InteractiveAppHostAdapter(service_config)
    request = {'command': 'create_session', 'session_id': 'incomplete-session', 'id': 'incomplete-request'}
    try:
        adapter.command(request)
        paths = list((service_config.workspace_root / 'command_receipts').glob('*/*/receipt.json'))
        path = next(path for path in paths if json.loads(path.read_text())['request_id'] == request['id'])
        adapter.close()
        path.unlink()  # Crash fixture: durable claim exists, record write did not finish.
        result = adapter.command({'command': 'command_receipt', 'request_id': request['id']})
        assert result['state'] == 'unknown'
        with pytest.raises(AppHostError):
            adapter.command(request)
        assert 'incomplete-session' not in json.dumps(adapter.command({'command': 'list_sessions'}))
    finally:
        adapter.close()


def test_receipt_storage_failure_prevents_mutation(service_config):
    adapter = InteractiveAppHostAdapter(service_config)
    try:
        adapter.command({'command': 'ping'})
        root = service_config.workspace_root / 'command_receipts'
        assert not root.exists()
        root.write_text('blocked storage')
        for command in ('request_pause', 'request_cancel'):
            with pytest.raises(AppHostError) as control_error:
                adapter.command({'command': command, 'run_id': 'absent-run'})
            assert control_error.value.status['field_path'] == 'run_id'
        with pytest.raises(AppHostError):
            adapter.command({'command': 'create_session', 'session_id': 'not-created', 'id': 'storage-failure'})
        assert 'not-created' not in json.dumps(adapter.command({'command': 'list_sessions'}))
        assert adapter.command({'command': 'ping'})['independent_control']
    finally:
        adapter.close()


@pytest.mark.parametrize("damage", ["digest", "legacy", "conflicting"])
def test_retained_result_corruption_is_explicit(service_config, damage):
    adapter = InteractiveAppHostAdapter(service_config)
    request = {'command': 'create_session', 'session_id': 'retained-session', 'id': 'retained-request'}
    try:
        adapter.command(request)
        adapter.close()
        paths = (service_config.workspace_root / 'command_receipts').glob('*/*/receipt.json')
        path = next(p for p in paths if json.loads(p.read_text())['request_id'] == request['id'])
        record = json.loads(path.read_text())
        if damage == 'digest':
            record['response']['result'] = {'tampered': True}
        elif damage == 'legacy':
            del record['response']
        else:
            record['response_ref'] = {}
        path.write_text(json.dumps(record))
        with pytest.raises(AppHostError):
            adapter.command({'command': 'command_receipt_result', 'request_id': request['id']})
        with pytest.raises(AppHostError):
            adapter.command(request)
    finally:
        adapter.close()
