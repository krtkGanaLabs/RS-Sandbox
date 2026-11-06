"""Retention: archive idle conversations, delete old traces.

Conversations are archived, never deleted here - the user deletes them. Traces
and their tool payloads can contain code, so they are removed after a short
window. Runs once at startup; cheap, idempotent.
"""

from __future__ import annotations

from datetime import timedelta
from typing import Any

from redsquirrel.storage.repositories._common import now, to_db


def apply_retention(db: Any, archive_after_days: int, trace_days: int) -> dict[str, int]:
    current = now()
    archive_before = to_db(current - timedelta(days=archive_after_days))
    traces_before = to_db(current - timedelta(days=trace_days))
    with db.transaction() as conn:
        archived = conn.execute(
            "UPDATE conversations SET archived_at = ? WHERE archived_at IS NULL AND updated_at < ?",
            (to_db(current), archive_before)).rowcount
        deleted = conn.execute("DELETE FROM traces WHERE started_at < ?", (traces_before,)).rowcount
    return {"archived_conversations": archived, "deleted_traces": deleted}
