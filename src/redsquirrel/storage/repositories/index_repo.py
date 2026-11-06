from __future__ import annotations

import uuid

from redsquirrel.domain.ids import RepoId, RunId
from redsquirrel.domain.models import IndexRun, IndexStatus
from redsquirrel.storage.engine import Database
from redsquirrel.storage.repositories._common import from_db, now, to_db


class IndexRunDao:
    def __init__(self, db: Database) -> None:
        self.db = db

    def start(self, rid: RepoId, backend: str) -> IndexRun:
        run = IndexRun(id=RunId(uuid.uuid4().hex), repo_id=rid,
                       status=IndexStatus.QUEUED, started_at=now(), backend=backend)
        self.db.connection.execute(
            "INSERT INTO index_runs(id, repo_id, status, backend, started_at) VALUES (?,?,?,?,?)",
            (run.id, rid, run.status.value, backend, to_db(run.started_at)),
        )
        return run

    def update(self, run_id: RunId, **fields: object) -> None:
        """Progress updates. Called often enough that the UI can poll a real
        percentage instead of a spinner."""
        if not fields:
            return
        allowed = {"status", "files_total", "files_parsed", "files_failed",
                   "symbols_written", "edges_written", "error", "finished_at"}
        sets, vals = [], []
        for k, v in fields.items():
            if k not in allowed:
                raise KeyError(f"unknown index_runs column {k!r}")
            sets.append(f"{k}=?")
            vals.append(v.value if isinstance(v, IndexStatus) else v)
        vals.append(run_id)
        self.db.connection.execute(f"UPDATE index_runs SET {','.join(sets)} WHERE id=?", vals)

    def finish(self, run_id: RunId, status: IndexStatus, error: str | None = None) -> None:
        self.update(run_id, status=status, error=error, finished_at=to_db(now()))

    def get(self, run_id: RunId) -> IndexRun | None:
        row = self.db.connection.execute("SELECT * FROM index_runs WHERE id=?", (run_id,)).fetchone()
        return self._map(row) if row else None

    def latest(self, rid: RepoId) -> IndexRun | None:
        row = self.db.connection.execute(
            "SELECT * FROM index_runs WHERE repo_id=? ORDER BY started_at DESC LIMIT 1", (rid,)
        ).fetchone()
        return self._map(row) if row else None

    @staticmethod
    def _map(row) -> IndexRun:  # type: ignore[no-untyped-def]
        return IndexRun(
            id=RunId(row["id"]), repo_id=RepoId(row["repo_id"]),
            status=IndexStatus(row["status"]), backend=row["backend"],
            started_at=from_db(row["started_at"]),  # type: ignore[arg-type]
            finished_at=from_db(row["finished_at"]),
            files_total=row["files_total"], files_parsed=row["files_parsed"],
            files_failed=row["files_failed"], symbols_written=row["symbols_written"],
            edges_written=row["edges_written"], error=row["error"],
        )
