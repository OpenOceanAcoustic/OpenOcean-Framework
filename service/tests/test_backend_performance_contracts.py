"""Authored regressions for performance changes. Execution explicitly deferred."""
import json
import os
import subprocess
import sys
import threading
import time
from concurrent.futures import ThreadPoolExecutor
from types import SimpleNamespace

import pytest

from openocean_service.adapters.host_channel import ChannelFault
from openocean_service.adapters.app_host import AppHostError
from openocean_service.adapters.multiplex_channel import MultiplexHostChannel
from openocean_service.performance import PerformancePolicy
from openocean_service.services.engine.observation import ObservationService
from openocean_service.services.ops_service import OpsService
from openocean_service.state.memory_store import SessionRecord
from openocean_service.state.history_index import HistoryIndex
from openocean_service.state.event_ring import EventRing


def channel(script, policy=None):
    process = subprocess.Popen([sys.executable, '-u', '-c', script], stdin=subprocess.PIPE,
                               stdout=subprocess.PIPE, stderr=subprocess.PIPE, start_new_session=os.name == 'posix')
    return MultiplexHostChannel(process, 65536, 4096, policy or PerformancePolicy())


def request(stream, number, command='run_status', timeout=2):
    payload = json.dumps({'id': str(number), 'command': command}).encode() + b'\n'
    return stream.exchange(str(number), command, payload, time.monotonic() + timeout)


def test_correlated_channel_accepts_out_of_order_responses():
    stream = channel("""
import sys,json
requests=[json.loads(sys.stdin.readline()) for _ in range(2)]
for r in reversed(requests):
 print(json.dumps({**r,'ok':True,'result':{'original':r['id']}}),flush=True)
sys.stdin.read()
""")
    try:
        with ThreadPoolExecutor(2) as executor:
            first = executor.submit(request, stream, 1)
            second = executor.submit(request, stream, 2)
            assert first.result()['result']['original'] == '1'
            assert second.result()['result']['original'] == '2'
    finally:
        stream.close()


def test_late_timed_out_mutation_does_not_corrupt_next_response():
    stream = channel("""
import sys,json,time
r=json.loads(sys.stdin.readline());time.sleep(.1)
print(json.dumps({**r,'ok':True,'result':{}}),flush=True)
r=json.loads(sys.stdin.readline())
print(json.dumps({**r,'ok':True,'result':{}}),flush=True)
sys.stdin.read()
""")
    try:
        with pytest.raises(ChannelFault) as failure:
            request(stream, 1, 'start_run', .03)
        assert failure.value.code == 'DeadlineExceeded'
        assert request(stream, 2)['id'] == '2'
    finally:
        stream.close()


def test_queue_refusal_leaves_fault_channel_available():
    stream = channel('import sys; sys.stdin.read()', PerformancePolicy(command_queue_bytes=4))
    try:
        with pytest.raises(ChannelFault) as failure:
            request(stream, 1, 'start_run')
        assert failure.value.code == 'ResourceExhausted'
        assert stream._fault is None
    finally:
        stream.close()


def test_saved_document_has_one_graph_and_independent_compatibility_projection():
    document = {'format': 'openocean.blueprint_document', 'graph': {'nodes': [{'id': 'a'}]}, 'revision': 3}
    record = SessionRecord('s', blueprint_document=document)
    document['graph']['nodes'][0]['id'] = 'foreign'
    assert record.graph['nodes'][0]['id'] == 'a'
    saved = record.to_storage_json()
    assert 'graph' not in saved and saved['state_version'] == 3
    restored = SessionRecord.from_json(saved)
    projected = restored.to_json()
    projected['graph']['nodes'][0]['id'] = 'changed'
    assert restored.graph['nodes'][0]['id'] == 'a'


def test_history_cursor_reads_metadata_without_loading_result_payloads(tmp_path):
    reads = []
    def read(path):
        reads.append(path)
        return json.loads(path.read_text())
    for number in range(4):
        (tmp_path / f'r{number}.json').write_text(json.dumps({'run_id': f'r{number}', 'session_id': 's', 'lifecycle': 'completed', 'result': {'private': 'large'}}))
    index = HistoryIndex(tmp_path, read)
    reads.clear()
    first = index.page(limit=2)
    second = index.page(after=first['next_cursor'], limit=2)
    assert [r['run_id'] for r in first['runs'] + second['runs']] == ['r0', 'r1', 'r2', 'r3']
    assert all('result' not in r for r in first['runs'])
    assert second['next_cursor'] is None and not reads


def test_runtime_event_ring_returns_bounded_stable_pages():
    events = EventRing(capacity=8)
    for number in range(5):
        events.push('run', 'node.completed', str(number))

    first = events.since('run', 0, 2)
    second = events.since('run', first['next_sequence'], 2)
    final = events.since('run', second['next_sequence'], 2)

    assert [item['sequence'] for item in first['events']] == [1, 2]
    assert [item['sequence'] for item in second['events']] == [3, 4]
    assert [item['sequence'] for item in final['events']] == [5]
    assert not first['exhausted'] and not second['exhausted'] and final['exhausted']


def test_archived_event_host_failure_is_not_masked_by_the_runtime_ring():
    def fail(_request):
        raise AppHostError('archive damaged', status={'code': 'CacheCorrupt'})

    service = ObservationService(
        config=None,
        events=EventRing(capacity=8),
        host_documents=SimpleNamespace(_host_command=fail),
        store=SimpleNamespace(get_run=lambda _run_id: object()),
    )
    service.events.push('run', 'runtime.fallback', 'stale')

    with pytest.raises(AppHostError) as failure:
        service.events_since('run', 0, 10)
    assert failure.value.status['code'] == 'CacheCorrupt'


def test_lifecycle_history_page_has_bounded_sql_work(tmp_path, monkeypatch):
    for number in range(512):
        record = {'run_id': f'a{number:04}', 'session_id': 's', 'lifecycle': 'completed'}
        (tmp_path / f'a{number:04}.json').write_text(json.dumps(record))
    for number in range(2):
        record = {'run_id': f'z{number:04}', 'session_id': 's', 'lifecycle': 'running'}
        (tmp_path / f'z{number:04}.json').write_text(json.dumps(record))
    index = HistoryIndex(tmp_path, lambda source: json.loads(source.read_text()))
    sql_steps = 0
    connect = index._connect

    def instrumented_connect():
        nonlocal sql_steps
        db = connect()
        db.set_progress_handler(lambda: _count_step(), 1)
        return db

    def _count_step():
        nonlocal sql_steps
        sql_steps += 1
        return 0

    monkeypatch.setattr(index, '_connect', instrumented_connect)
    page = index.page(limit=1, lifecycle='running')

    assert [item['run_id'] for item in page['runs']] == ['z0000']
    assert sql_steps < 500


def test_ops_history_and_dry_reconciliation_do_not_read_run_records(tmp_path):
    for run_id in ('run-a', 'run-b'):
        record = {'run_id': run_id, 'session_id': 'session', 'lifecycle': 'running',
                  'created_unix': 1, 'updated_unix': 1}
        (tmp_path / f'{run_id}.json').write_text(json.dumps(record))
    index = HistoryIndex(tmp_path, lambda source: json.loads(source.read_text()))

    def reject_full_record_scan(*_args, **_kwargs):
        raise AssertionError('run JSON records must not be scanned')

    store = SimpleNamespace(history_index=index, list_runs=reject_full_record_scan)
    service = OpsService(SimpleNamespace(config=None, store=store))

    listed = service.list_runs('running', limit=1)
    assert [item['run_id'] for item in listed['runs']] == ['run-a']
    assert listed['next_cursor'] == 'run-a'
    reconciled = service.reconcile_stuck_runs(dry_run=True, stuck_seconds=1, limit=1)
    assert reconciled['candidates'] == ['run-a']
    assert reconciled['next_cursor'] == 'run-a'


@pytest.mark.parametrize('values', [{'io_workers': 0}, {'inline_run_bytes': 600*1024**2}, {'compile_timeout_ms': True}])
def test_invalid_resource_policy_is_rejected(values):
    with pytest.raises(ValueError):
        PerformancePolicy(**values)


def test_corrupt_auxiliary_history_index_rebuilds_without_changing_records(tmp_path):
    record = {'run_id': 'r', 'session_id': 's', 'lifecycle': 'completed'}
    path = tmp_path / 'r.json'
    path.write_text(json.dumps(record))
    before = path.read_bytes()
    (tmp_path / '.history-index.sqlite3').write_bytes(b'not a SQLite database')
    index = HistoryIndex(tmp_path, lambda source: json.loads(source.read_text()))
    assert index.page()['runs'][0]['run_id'] == 'r'
    assert path.read_bytes() == before
    assert list(tmp_path.glob('.history-index.sqlite3.damaged-*'))


def test_conflicting_legacy_document_migration_is_rejected():
    with pytest.raises(ValueError, match='disagrees'):
        SessionRecord.from_json({'state_version': 2, 'session_id': 's',
            'graph': {'id': 'wrong'}, 'blueprint_document': {'graph': {'id': 'right'}}})


def test_atomic_state_write_flushes_parent_directory_on_posix(tmp_path, monkeypatch):
    import os
    import stat
    from openocean_service.state.memory_store import FileBackedStateStore

    observed = []
    original = os.fsync

    def flush(descriptor):
        observed.append(stat.S_ISDIR(os.fstat(descriptor).st_mode))
        original(descriptor)

    monkeypatch.setattr(os, "fsync", flush)
    FileBackedStateStore._write_json(tmp_path / "state.json", {"revision": 1})
    assert observed == ([False, True] if os.name == "posix" else [False])
