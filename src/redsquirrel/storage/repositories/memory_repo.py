"""Remembered facts, decisions and notes, per repository or per user.

An entry about a file keeps that file's hash from when it was written. When the
file changes, the entry is reported as stale rather than silently trusted.
"""

from __future__ import annotations

import uuid
from dataclasses import dataclass
from typing import Any

from redsquirrel.storage.repositories._common import now, to_db

KINDS = ("fact", "decision", "note", "preference")


@dataclass(slots=True)
class MemoryEntry:
    id: str
    scope: str
    repo_id: str | None
    kind: str
    content: str
    source_path: str | None
    stale: bool
    created_at: str


class MemoryDao:
    def __init__(self, db: Any) -> None:
        self.db = db

    def add(self, scope: str, kind: str, content: str, repo_id: str | None = None,
            source_path: str | None = None, source_hash: str | None = None) -> str:
        if kind not in KINDS:
            raise ValueError(f"kind must be one of {KINDS}")
        if not content.strip():
            raise ValueError("nothing to remember")
        entry_id = uuid.uuid4().hex
        with self.db.transaction() as conn:
            conn.execute(
                "INSERT INTO memory(id, scope, repo_id, kind, content, source_path, source_hash, "
                "created_at) VALUES (?, ?, ?, ?, ?, ?, ?, ?)",
                (entry_id, scope, repo_id if scope == "repository" else None, kind,
                 content.strip(), source_path, source_hash, to_db(now())))
        return entry_id

    def recall(self, repo_id: str, query: str = "", limit: int = 30) -> list[MemoryEntry]:
        """Repository entries plus the user's own, newest first; stale ones flagged."""
        sql = ("SELECT m.*, f.sha256 AS current_hash FROM memory m "
               "LEFT JOIN files f ON f.repo_id = m.repo_id AND f.rel_path = m.source_path "
               "WHERE (m.scope = 'user' OR m.repo_id = ?)")
        params: list[Any] = [repo_id]
        if query.strip():
            sql += " AND m.content LIKE ?"
            params.append(f"%{query.strip()}%")
        sql += " ORDER BY m.created_at DESC LIMIT ?"
        params.append(limit)
        rows = self.db.connection.execute(sql, params).fetchall()
        return [MemoryEntry(
            id=row["id"], scope=row["scope"], repo_id=row["repo_id"], kind=row["kind"],
            content=row["content"], source_path=row["source_path"],
            stale=bool(row["source_hash"]) and row["current_hash"] != row["source_hash"],
            created_at=row["created_at"]) for row in rows]

    def delete(self, entry_id: str) -> bool:
        with self.db.transaction() as conn:
            return conn.execute("DELETE FROM memory WHERE id = ?", (entry_id,)).rowcount > 0
