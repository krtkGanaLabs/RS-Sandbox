"""Reads and writes for the repository profile.

The profile is derived data: everything in here can be rebuilt from the index
and the working tree. It is stored anyway because rebuilding it costs a walk of
every file on every question, and because storing it makes "has this changed?"
a hash comparison rather than a judgement.
"""

from __future__ import annotations

from typing import Any

from redsquirrel.domain.ids import RepoId
from redsquirrel.storage.engine import Database
from redsquirrel.storage.repositories._common import now


class ProfileDao:
    def __init__(self, db: Database) -> None:
        self.db = db

    def hashes(self, repo_id: RepoId) -> dict[str, str]:
        """section -> source_hash, for deciding what needs recomputing."""
        rows = self.db.connection.execute(
            "SELECT section, source_hash FROM repo_profile WHERE repo_id = ?",
            (repo_id,),
        ).fetchall()
        return {row["section"]: row["source_hash"] for row in rows}

    def sections(self, repo_id: RepoId) -> dict[str, str]:
        rows = self.db.connection.execute(
            "SELECT section, content FROM repo_profile WHERE repo_id = ? ORDER BY section",
            (repo_id,),
        ).fetchall()
        return {row["section"]: row["content"] for row in rows}

    def upsert(self, repo_id: RepoId, section: str, source_hash: str,
               content: str, tokens: int, sources: list[tuple[str, str]]) -> None:
        with self.db.transaction() as conn:
            conn.execute(
                """INSERT INTO repo_profile
                       (repo_id, section, source_hash, content, tokens, updated_at)
                   VALUES (?, ?, ?, ?, ?, ?)
                   ON CONFLICT(repo_id, section) DO UPDATE SET
                       source_hash = excluded.source_hash,
                       content     = excluded.content,
                       tokens      = excluded.tokens,
                       updated_at  = excluded.updated_at""",
                (repo_id, section, source_hash, content, tokens, now()),
            )
            conn.execute(
                "DELETE FROM repo_profile_source WHERE repo_id = ? AND section = ?",
                (repo_id, section),
            )
            if sources:
                conn.executemany(
                    """INSERT OR REPLACE INTO repo_profile_source
                           (repo_id, section, rel_path, sha256)
                       VALUES (?, ?, ?, ?)""",
                    [(repo_id, section, rel_path, sha) for rel_path, sha in sources],
                )

    def sources(self, repo_id: RepoId) -> list[dict[str, Any]]:
        rows = self.db.connection.execute(
            """SELECT section, rel_path, sha256 FROM repo_profile_source
               WHERE repo_id = ? ORDER BY section, rel_path""",
            (repo_id,),
        ).fetchall()
        return [dict(row) for row in rows]

    def clear(self, repo_id: RepoId) -> None:
        with self.db.transaction() as conn:
            conn.execute("DELETE FROM repo_profile WHERE repo_id = ?", (repo_id,))
            conn.execute("DELETE FROM repo_profile_source WHERE repo_id = ?", (repo_id,))
