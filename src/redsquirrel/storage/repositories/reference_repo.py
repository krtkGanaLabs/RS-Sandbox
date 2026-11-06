"""Reads and writes for "find all references".

Kept out of the graph tables on purpose: references outnumber call edges by
roughly an order of magnitude, and sharing an index with them would make every
existing traversal pay for a feature it does not use.
"""

from __future__ import annotations

from typing import Any

from redsquirrel.domain.ids import RepoId
from redsquirrel.storage.engine import Database

_INSERT = """INSERT OR IGNORE INTO symbol_references
             (repo_id, symbol_id, file_id, line, kind, enclosing_id,
              confidence, resolution)
             VALUES (:repo_id, :symbol_id, :file_id, :line, :kind,
                     :enclosing_id, :confidence, :resolution)"""

_DELETE_BATCH = 500
"""SQLite caps host parameters per statement; a full reindex of a large tree
re-parses far more files than that, so the scoped delete runs in batches."""


class ReferenceDao:
    def __init__(self, db: Database) -> None:
        self.db = db

    def replace_for_repo(self, repo_id: RepoId, rows: list[dict[str, Any]]) -> int:
        """Rewrite every reference for a repository, in one transaction.

        Whole-repository replacement matches how resolution works: edges are
        recomputed from the full symbol index, so a partial rewrite would leave
        references pointing at symbols that moved in files this run did not
        re-parse.
        """
        with self.db.transaction() as conn:
            conn.execute("DELETE FROM symbol_references WHERE repo_id = ?", (repo_id,))
            if rows:
                conn.executemany(_INSERT, rows)
        return len(rows)

    def replace_for_files(
        self, repo_id: RepoId, file_ids: set[str], rows: list[dict[str, Any]]
    ) -> int:
        """Rewrite references for the files that were re-parsed, and only those.

        An incremental run resolves call sites only for changed files - files it
        did not re-parse are rehydrated from SQLite as symbols alone, with no
        call sites and no type mentions. Replacing the *whole* repository from
        that partial result therefore deletes every call, type and inherit
        reference belonging to an unchanged file, leaving `redsquirrel refs` quietly
        emptier after each incremental index. Scoping the delete to re-parsed
        files keeps the rest, matching how `write_edges` leaves untouched edges
        alone.

        Rows for unchanged files (the declaration rows, which are emitted from
        the merged symbol index) are already present and are ignored on insert.
        """
        with self.db.transaction() as conn:
            ids = list(file_ids)
            for start in range(0, len(ids), _DELETE_BATCH):
                batch = ids[start : start + _DELETE_BATCH]
                conn.execute(
                    "DELETE FROM symbol_references WHERE repo_id = ? AND file_id IN "
                    f"({','.join('?' * len(batch))})",
                    (repo_id, *batch),
                )
            # A file deleted from the tree is not in `file_ids` and will never
            # be re-parsed, so its references would otherwise survive forever.
            # They are invisible to `find` (which joins `files`) but they still
            # inflate `count_for` and the table.
            conn.execute(
                """DELETE FROM symbol_references
                   WHERE repo_id = :repo_id
                     AND file_id NOT IN (SELECT id FROM files WHERE repo_id = :repo_id)""",
                {"repo_id": repo_id},
            )
            if rows:
                conn.executemany(_INSERT, rows)
        return len(rows)

    CERTAIN = 0.7
    """Where `redsquirrel refs` splits certain from possible. Lives here so the split
    and the row budget cannot drift apart."""

    def find(self, repo_id: RepoId, qualified_name: str, limit: int = 200,
             per_group: bool = True) -> list[dict[str, Any]]:
        """Every reference to a symbol, most confident first.

        The limit is applied to each confidence group separately. Ordering by
        confidence and then cutting at 200 removed the *possible* rows first -
        which is exactly the group the feature exists to show. "61 certain, 16
        possible" becomes "61 certain, 0 possible" on a hot symbol, and silently
        looking certain is the failure this design set out to avoid.
        """
        if per_group:
            rows = self._find_group(repo_id, qualified_name, limit, certain=True)
            rows += self._find_group(repo_id, qualified_name, limit, certain=False)
            return rows
        return self._find_group(repo_id, qualified_name, limit, certain=None)

    def _find_group(self, repo_id: RepoId, qualified_name: str, limit: int,
                    certain: bool | None) -> list[dict[str, Any]]:
        if certain is None:
            band = ""
        elif certain:
            band = "AND r.confidence >= :floor"
        else:
            band = "AND r.confidence < :floor"
        rows = self.db.connection.execute(
            """
            SELECT f.rel_path        AS rel_path,
                   r.line            AS line,
                   r.kind            AS kind,
                   r.confidence      AS confidence,
                   r.resolution      AS resolution,
                   enc.qualified_name AS enclosing
            FROM symbol_references r
            JOIN symbols target ON target.id = r.symbol_id
            JOIN files   f      ON f.id      = r.file_id
            LEFT JOIN symbols enc ON enc.id  = r.enclosing_id
            WHERE r.repo_id = :repo_id AND target.qualified_name = :qualified_name
            """ + band + """
            ORDER BY r.confidence DESC, f.rel_path, r.line
            LIMIT :limit
            """,
            {"repo_id": repo_id, "qualified_name": qualified_name, "limit": limit,
             "floor": self.CERTAIN},
        ).fetchall()
        return [dict(row) for row in rows]

    def count_for(self, repo_id: RepoId, qualified_name: str) -> dict[str, int]:
        rows = self.db.connection.execute(
            """
            SELECT r.kind AS kind, COUNT(*) AS n
            FROM symbol_references r
            JOIN symbols target ON target.id = r.symbol_id
            WHERE r.repo_id = :repo_id AND target.qualified_name = :qualified_name
            GROUP BY r.kind
            """,
            {"repo_id": repo_id, "qualified_name": qualified_name},
        ).fetchall()
        return {row["kind"]: row["n"] for row in rows}
