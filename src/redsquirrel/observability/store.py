"""Persist traces to SQLite so the UI can show them after the run ends."""

from __future__ import annotations

import json
from datetime import UTC, datetime

from redsquirrel.observability.trace import Trace
from redsquirrel.storage.engine import Database


def _ts(epoch: float) -> str:
    return datetime.fromtimestamp(epoch, UTC).isoformat()


class TraceStore:
    def __init__(self, db: Database) -> None:
        self.db = db

    def save(self, trace: Trace) -> None:
        with self.db.transaction() as conn:
            conn.execute(
                """INSERT INTO traces(id, conversation_id, repo_id, question, started_at,
                        finished_at, status, intent, context_tokens, error,
                        model_provenance_json)
                   VALUES (?,?,?,?,?,?,?,?,?,?,?)
                   ON CONFLICT(id) DO UPDATE SET finished_at=excluded.finished_at,
                        status=excluded.status, intent=excluded.intent,
                        context_tokens=excluded.context_tokens, error=excluded.error,
                        model_provenance_json=excluded.model_provenance_json""",
                (trace.id, trace.conversation_id, trace.repo_id, trace.question,
                 _ts(trace.started_at), datetime.now(UTC).isoformat(), trace.status,
                 trace.intent, trace.context_tokens, trace.error,
                 json.dumps(trace.model_provenance, separators=(",", ":"))),
            )
            conn.executemany(
                """INSERT OR REPLACE INTO trace_steps(id, trace_id, seq, kind, name,
                        started_at, duration_ms, input_json, output_json, error)
                   VALUES (?,?,?,?,?,?,?,?,?,?)""",
                [(s.id, trace.id, s.seq, s.kind, s.name, _ts(s.started_at),
                  s.duration_ms, s.input_summary, s.output_summary, s.error)
                 for s in trace.steps],
            )

    def get(self, trace_id: str) -> dict | None:
        row = self.db.connection.execute("SELECT * FROM traces WHERE id=?", (trace_id,)).fetchone()
        if not row:
            return None
        steps = self.db.connection.execute(
            "SELECT * FROM trace_steps WHERE trace_id=? ORDER BY seq", (trace_id,)
        ).fetchall()
        result = {**dict(row), "steps": [dict(s) for s in steps]}
        raw_provenance = result.pop("model_provenance_json", None)
        result["model_provenance"] = json.loads(raw_provenance) if raw_provenance else {}
        return result
