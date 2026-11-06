from __future__ import annotations

from collections.abc import Iterable

from redsquirrel.domain.ids import FileId, RepoId, SymbolId
from redsquirrel.domain.models import Symbol, SymbolKind
from redsquirrel.storage.engine import Database


class SymbolDao:
    def __init__(self, db: Database) -> None:
        self.db = db

    def replace_for_file(self, fid: FileId, symbols: Iterable[Symbol]) -> int:
        """Symbols are per-file and fully derived, so re-parsing a file replaces
        its whole symbol set rather than diffing it."""
        rows = [
            (s.id, s.repo_id, s.file_id, s.kind.value, s.name, s.qualified_name,
             s.start_line, s.end_line, s.signature, s.parent_symbol_id)
            for s in symbols
        ]
        with self.db.transaction() as conn:
            conn.execute("DELETE FROM symbols WHERE file_id = ?", (fid,))
            conn.executemany(
                """INSERT INTO symbols(id, repo_id, file_id, kind, name, qualified_name,
                                       start_line, end_line, signature, parent_symbol_id)
                   VALUES (?,?,?,?,?,?,?,?,?,?)""",
                rows,
            )
        return len(rows)

    def replace_for_files(self, batches: list[tuple[FileId, list[Symbol]]]) -> int:
        """The same thing for many files, in one transaction.

        The per-file version opens a transaction each time. On a full index of
        thirty thousand files that is thirty thousand BEGIN/COMMIT pairs against
        a WAL database, and it was the largest remaining stage of an index run
        once resolution was fixed.
        """
        if not batches:
            return 0
        total = 0
        with self.db.transaction() as conn:
            for fid, symbols in batches:
                rows = [
                    (s.id, s.repo_id, s.file_id, s.kind.value, s.name, s.qualified_name,
                     s.start_line, s.end_line, s.signature, s.parent_symbol_id)
                    for s in symbols
                ]
                conn.execute("DELETE FROM symbols WHERE file_id = ?", (fid,))
                if rows:
                    conn.executemany(
                        """INSERT INTO symbols(id, repo_id, file_id, kind, name,
                                               qualified_name, start_line, end_line,
                                               signature, parent_symbol_id)
                           VALUES (?,?,?,?,?,?,?,?,?,?)""",
                        rows,
                    )
                total += len(rows)
        return total

    def get(self, sid: SymbolId) -> Symbol | None:
        row = self.db.connection.execute("SELECT * FROM symbols WHERE id=?", (sid,)).fetchone()
        return self._map(row) if row else None

    def for_file(self, fid: FileId) -> list[Symbol]:
        rows = self.db.connection.execute(
            "SELECT * FROM symbols WHERE file_id=? ORDER BY start_line", (fid,)
        ).fetchall()
        return [self._map(r) for r in rows]

    def by_qualified_name(self, rid: RepoId, qname: str) -> list[Symbol]:
        rows = self.db.connection.execute(
            "SELECT * FROM symbols WHERE repo_id=? AND qualified_name=?", (rid, qname)
        ).fetchall()
        return [self._map(r) for r in rows]

    def by_name(self, rid: RepoId, name: str) -> list[Symbol]:
        rows = self.db.connection.execute(
            "SELECT * FROM symbols WHERE repo_id=? AND name=?", (rid, name)
        ).fetchall()
        return [self._map(r) for r in rows]

    def search(self, rid: RepoId, query: str, limit: int = 25) -> list[tuple[Symbol, float]]:
        """FTS5 match ranked by bm25. Returns (symbol, score) with score > 0."""
        rows = self.db.connection.execute(
            """SELECT s.*, bm25(symbols_fts) AS rank
               FROM symbols_fts
               JOIN symbols s ON s.rowid = symbols_fts.rowid
               WHERE symbols_fts MATCH ? AND s.repo_id = ?
               ORDER BY rank LIMIT ?""",
            (query, rid, limit),
        ).fetchall()
        # bm25 returns lower-is-better (negative); flip to a positive score.
        return [(self._map(r), -float(r["rank"])) for r in rows]

    def count(self, rid: RepoId) -> int:
        row = self.db.connection.execute(
            "SELECT COUNT(*) c FROM symbols WHERE repo_id=?", (rid,)
        ).fetchone()
        return int(row["c"])

    @staticmethod
    def _map(row) -> Symbol:  # type: ignore[no-untyped-def]
        return Symbol(
            id=SymbolId(row["id"]), repo_id=RepoId(row["repo_id"]), file_id=FileId(row["file_id"]),
            kind=SymbolKind(row["kind"]), name=row["name"], qualified_name=row["qualified_name"],
            start_line=row["start_line"], end_line=row["end_line"], signature=row["signature"],
            parent_symbol_id=SymbolId(row["parent_symbol_id"]) if row["parent_symbol_id"] else None,
        )
