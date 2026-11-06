from __future__ import annotations

from collections.abc import Iterable

from redsquirrel.domain.ids import FileId, RepoId, file_id
from redsquirrel.domain.models import Language, ParseStatus, SourceFile
from redsquirrel.storage.engine import Database
from redsquirrel.storage.repositories._common import from_db, now, to_db


class FileDao:
    def __init__(self, db: Database) -> None:
        self.db = db

    def bulk_upsert(self, files: Iterable[SourceFile]) -> int:
        rows = [
            (f.id, f.repo_id, f.rel_path, f.language.value, f.size_bytes, f.sha256,
             f.mtime_ns, f.parse_status.value, f.parse_error, to_db(f.indexed_at))
            for f in files
        ]
        with self.db.transaction() as conn:
            conn.executemany(
                """INSERT INTO files(id, repo_id, rel_path, language, size_bytes, sha256,
                                     mtime_ns, parse_status, parse_error, indexed_at)
                   VALUES (?,?,?,?,?,?,?,?,?,?)
                   ON CONFLICT(id) DO UPDATE SET
                       size_bytes=excluded.size_bytes, sha256=excluded.sha256,
                       mtime_ns=excluded.mtime_ns, parse_status=excluded.parse_status,
                       parse_error=excluded.parse_error, indexed_at=excluded.indexed_at""",
                rows,
            )
        return len(rows)

    def get(self, fid: FileId) -> SourceFile | None:
        row = self.db.connection.execute("SELECT * FROM files WHERE id = ?", (fid,)).fetchone()
        return self._map(row) if row else None

    def get_by_path(self, rid: RepoId, rel_path: str) -> SourceFile | None:
        """Look up by deriving the id rather than matching the stored string.

        ``file_id`` normalises case and separators internally, so this resolves
        ``Core\\Session.H`` and ``core/session.h`` to the same row without a
        case-insensitive index or a second stored column.
        """
        return self.get(file_id(rid, rel_path))

    def list(self, rid: RepoId, prefix: str | None = None, limit: int = 5000) -> list[SourceFile]:
        if prefix:
            rows = self.db.connection.execute(
                "SELECT * FROM files WHERE repo_id = ? AND rel_path LIKE ? ORDER BY rel_path LIMIT ?",
                (rid, f"{prefix}%", limit),
            ).fetchall()
        else:
            rows = self.db.connection.execute(
                "SELECT * FROM files WHERE repo_id = ? ORDER BY rel_path LIMIT ?", (rid, limit)
            ).fetchall()
        return [self._map(r) for r in rows]

    def stale_or_new(self, rid: RepoId, candidates: dict[FileId, str]) -> set[FileId]:
        """Given ``{file_id: sha256}`` from a fresh scan, return the ids whose
        stored hash differs or that are unknown. This is the whole of incremental
        indexing: hash comparison, no timestamps, no watchers."""
        known = {
            r["id"]: r["sha256"]
            for r in self.db.connection.execute(
                "SELECT id, sha256 FROM files WHERE repo_id = ?", (rid,)
            )
        }
        return {fid for fid, sha in candidates.items() if known.get(fid) != sha}

    def count(self, rid: RepoId) -> int:
        row = self.db.connection.execute(
            "SELECT COUNT(*) c FROM files WHERE repo_id=?", (rid,)
        ).fetchone()
        return int(row["c"])

    def set_status(self, fid: FileId, status: ParseStatus, error: str | None = None) -> None:
        self.db.connection.execute(
            "UPDATE files SET parse_status=?, parse_error=?, indexed_at=? WHERE id=?",
            (status.value, error, to_db(now()), fid),
        )

    def set_status_bulk(
        self, rows: list[tuple[FileId, ParseStatus, str | None]]
    ) -> None:
        """One transaction for every file's parse status.

        The connection runs in autocommit, so the per-file version of this was
        thirty thousand separate transactions on a large repository. WAL keeps
        that from being catastrophic, but it is still pure overhead against a
        single executemany.
        """
        if not rows:
            return
        stamp = to_db(now())
        with self.db.transaction() as conn:
            conn.executemany(
                "UPDATE files SET parse_status=?, parse_error=?, indexed_at=? WHERE id=?",
                [(status.value, error, stamp, fid) for fid, status, error in rows],
            )

    def delete_missing(self, rid: RepoId, present: set[FileId]) -> int:
        cur = self.db.connection.execute("SELECT id FROM files WHERE repo_id = ?", (rid,))
        gone = [r["id"] for r in cur if r["id"] not in present]
        if gone:
            self.db.connection.executemany("DELETE FROM files WHERE id = ?", [(g,) for g in gone])
        return len(gone)

    @staticmethod
    def _map(row) -> SourceFile:  # type: ignore[no-untyped-def]
        return SourceFile(
            id=FileId(row["id"]), repo_id=RepoId(row["repo_id"]), rel_path=row["rel_path"],
            language=Language(row["language"]), size_bytes=row["size_bytes"],
            sha256=row["sha256"], mtime_ns=row["mtime_ns"],
            parse_status=ParseStatus(row["parse_status"]), parse_error=row["parse_error"],
            indexed_at=from_db(row["indexed_at"]),
        )
