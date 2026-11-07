"""The files a conversation is working with, kept so follow-up questions start from them."""

from __future__ import annotations

from typing import Any

from redsquirrel.storage.repositories._common import now, to_db


class WorkingSetDao:
    def __init__(self, db: Any) -> None:
        self.db = db

    def add(self, conversation_id: str, rel_paths: list[str], source: str) -> None:
        """Adds or refreshes files; ones the person removed stay removed."""
        stamp = to_db(now())
        with self.db.transaction() as conn:
            for rel_path in dict.fromkeys(rel_paths):
                conn.execute(
                    "INSERT INTO working_set(conversation_id, rel_path, source, updated_at) VALUES (?, ?, ?, ?) "
                    "ON CONFLICT(conversation_id, rel_path) DO UPDATE SET updated_at = excluded.updated_at, "
                    "source = CASE WHEN excluded.source = 'edited' THEN 'edited' ELSE working_set.source END",
                    (conversation_id, rel_path, source, stamp))

    def list(self, conversation_id: str, limit: int = 20) -> list[dict[str, str]]:
        """Newest first, without the removed ones."""
        rows = self.db.connection.execute(
            "SELECT rel_path, source FROM working_set WHERE conversation_id = ? AND excluded = 0 "
            "ORDER BY updated_at DESC, rel_path LIMIT ?", (conversation_id, limit)).fetchall()
        return [{"rel_path": row["rel_path"], "source": row["source"]} for row in rows]

    def exclude(self, conversation_id: str, rel_path: str) -> None:
        with self.db.transaction() as conn:
            conn.execute("UPDATE working_set SET excluded = 1 WHERE conversation_id = ? AND rel_path = ?",
                         (conversation_id, rel_path))
