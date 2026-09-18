"""Rebuildable metadata index; JSON records and published artifacts remain authoritative."""
from contextlib import closing
from pathlib import Path
import json
import sqlite3
import logging
from threading import RLock
from uuid import uuid4
from typing import Callable


class HistoryIndex:
    def __init__(self, root: Path, read: Callable[[Path], dict]):
        self.root = root
        self.path = root / '.history-index.sqlite3'
        self._read = read
        self._gate = RLock()
        try:
            self._initialize()
        except sqlite3.DatabaseError as error:
            if getattr(error, 'sqlite_errorcode', None) not in {sqlite3.SQLITE_CORRUPT, sqlite3.SQLITE_NOTADB}:
                raise
            # Preserve the damaged auxiliary index as evidence; never alter records.
            suffix = '.damaged-' + uuid4().hex
            for extension in ('', '-wal', '-shm'):
                path = Path(str(self.path) + extension)
                if path.exists():
                    path.rename(Path(str(path) + suffix))
            logging.getLogger(__name__).warning('Rebuilding corrupt history index: %s', error)
            self._initialize()

    def _initialize(self):
        with closing(self._connect()) as db, db:
            db.execute('CREATE TABLE IF NOT EXISTS runs (id TEXT PRIMARY KEY, lifecycle TEXT NOT NULL, mtime INTEGER NOT NULL, bytes INTEGER NOT NULL, metadata TEXT NOT NULL)')
            columns = {row[1] for row in db.execute('PRAGMA table_info(runs)')}
            added_columns = {'session_id', 'admission', 'needs_reconciliation', 'created_unix', 'updated_unix'} - columns
            upgrade = bool(added_columns)
            if 'session_id' not in columns:
                db.execute("ALTER TABLE runs ADD COLUMN session_id TEXT NOT NULL DEFAULT ''")
            if 'admission' not in columns:
                db.execute('ALTER TABLE runs ADD COLUMN admission INTEGER NOT NULL DEFAULT 0')
            if 'needs_reconciliation' not in columns:
                db.execute('ALTER TABLE runs ADD COLUMN needs_reconciliation INTEGER NOT NULL DEFAULT 0')
            if 'created_unix' not in columns:
                db.execute('ALTER TABLE runs ADD COLUMN created_unix REAL NOT NULL DEFAULT 0')
            if 'updated_unix' not in columns:
                db.execute('ALTER TABLE runs ADD COLUMN updated_unix REAL NOT NULL DEFAULT 0')
            db.execute('CREATE INDEX IF NOT EXISTS runs_session_admission ON runs(session_id, admission)')
            db.execute('CREATE INDEX IF NOT EXISTS runs_lifecycle_id ON runs(lifecycle, id)')
            db.execute('CREATE INDEX IF NOT EXISTS runs_reconciliation_id ON runs(needs_reconciliation, id)')
            db.execute('CREATE INDEX IF NOT EXISTS runs_lifecycle_age ON runs(lifecycle, updated_unix, created_unix, id)')
            known = {row[0]: (row[1], row[2]) for row in db.execute('SELECT id, mtime, bytes FROM runs')}
        # Stat-only reconciliation after crashes; decode only new or changed records.
        for path in self.root.glob('*.json'):
            stat = path.stat()
            previous = known.pop(path.stem, None)
            if upgrade or previous != (stat.st_mtime_ns, stat.st_size):
                self.update(path, self._read(path))
        for run_id in known:
            self.remove(run_id)

    def _connect(self):
        db = sqlite3.connect(self.path, timeout=10)
        db.execute('PRAGMA journal_mode=WAL')
        return db

    def update(self, path: Path, data: dict):
        stat = path.stat()
        metadata = {key: data.get(key, '') for key in ('run_id', 'session_id', 'lifecycle', 'snapshot_path', 'report_path', 'created_unix', 'updated_unix')}
        with self._gate, closing(self._connect()) as db, db:
            uncertain = (data.get('reconciliation_state') in {'required', 'in_progress', 'manual_required'} or
                         bool((data.get('status') or {}).get('reconciliation_required')))
            admission = uncertain or data['lifecycle'] in {'queued', 'running', 'pausing', 'paused', 'resuming', 'cancelling', 'reconciling'}
            db.execute('INSERT OR REPLACE INTO runs (id,lifecycle,mtime,bytes,metadata,session_id,admission,needs_reconciliation,created_unix,updated_unix) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?)',
                       (data['run_id'], data['lifecycle'], stat.st_mtime_ns, stat.st_size, json.dumps(metadata, allow_nan=False),
                        data['session_id'], int(admission), int(uncertain),
                        float(data.get('created_unix') or 0), float(data.get('updated_unix') or 0)))

    def blocking_run(self, session_id: str, excluding: str = '') -> str | None:
        with closing(self._connect()) as db:
            row = db.execute('SELECT id FROM runs WHERE session_id = ? AND admission = 1 AND id != ? ORDER BY id LIMIT 1',
                             (session_id, excluding)).fetchone()
        return row[0] if row else None

    def remove(self, run_id: str):
        with self._gate, closing(self._connect()) as db, db:
            db.execute('DELETE FROM runs WHERE id = ?', (run_id,))

    def page(self, after: str = '', limit: int = 100, lifecycle: str | None = None):
        if type(limit) is not int or not 1 <= limit <= 1000:
            raise ValueError('history page limit must be 1..1000')
        with closing(self._connect()) as db:
            if lifecycle is None:
                rows = db.execute('SELECT id, metadata FROM runs WHERE id > ? ORDER BY id LIMIT ?', (after, limit + 1)).fetchall()
            else:
                rows = db.execute('SELECT id, metadata FROM runs WHERE id > ? AND lifecycle = ? ORDER BY id LIMIT ?', (after, lifecycle, limit + 1)).fetchall()
        return {'ok': True, 'runs': [json.loads(row[1]) for row in rows[:limit]],
                'next_cursor': rows[limit - 1][0] if len(rows) > limit else None}

    def list_metadata(self, lifecycle: str | None = None, *, limit: int = 1000) -> list[dict]:
        """Compatibility metadata list with a hard cap; new callers should use page()."""
        return self.page(limit=limit, lifecycle=lifecycle)['runs']

    def reconciliation_page(self, *, now: float, stuck_seconds: int,
                            after: str = '', limit: int = 100) -> dict:
        if type(limit) is not int or not 1 <= limit <= 1000:
            raise ValueError('reconciliation page limit must be 1..1000')
        cutoff = now - stuck_seconds
        with closing(self._connect()) as db:
            rows = db.execute(
                """SELECT id FROM (
                       SELECT id FROM runs WHERE needs_reconciliation = 1
                       UNION
                       SELECT id FROM runs
                       WHERE lifecycle IN ('running', 'queued')
                         AND MAX(updated_unix, created_unix) <= ?
                   ) WHERE id > ? ORDER BY id LIMIT ?""",
                (cutoff, after, limit + 1),
            ).fetchall()
        candidates = [row[0] for row in rows[:limit]]
        return {'candidates': candidates,
                'next_cursor': candidates[-1] if len(rows) > limit else None}
