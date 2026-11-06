"""Prose search over indexed documents.

Headings already live in ``symbols`` and are therefore already searchable. This
holds what headings cannot: the paragraph under them, which is where the
prerequisite, the version number and the actual command usually are.

Rows are keyed by ``file_id`` so an incremental re-index replaces exactly the
documents it re-read, the same contract references use. An FTS5 table takes no
foreign key, so that deletion is explicit rather than cascaded - which also
means every deletion path has to be written down, and is: per file here, per
repository in ``clear``, and wholesale in ``redsquirrel purge --docs``.
"""

from __future__ import annotations

from dataclasses import dataclass

from redsquirrel.domain.ids import FileId, RepoId
from redsquirrel.storage.engine import Database
from redsquirrel.storage.fts import to_fts_query


@dataclass(slots=True)
class DocHit:
    rel_path: str
    heading: str
    start_line: int
    end_line: int
    body: str
    score: float


class DocDao:
    def __init__(self, db: Database) -> None:
        self.db = db

    def replace_for_files(
        self, repo_id: RepoId, batches: list[tuple[FileId, str, list]]
    ) -> int:
        """(file_id, rel_path, sections) -> rows written.

        Delete-then-insert per file rather than upsert: a section that was
        renamed or removed has no row to update, and leaving it behind would
        let a deleted paragraph keep answering questions.
        """
        written = 0
        with self.db.transaction() as conn:
            for file_id_, rel_path, sections in batches:
                conn.execute("DELETE FROM doc_chunks WHERE file_id = ?", (file_id_,))
                for section in sections:
                    conn.execute(
                        "INSERT INTO doc_chunks"
                        " (heading, body, repo_id, file_id, rel_path, start_line, end_line)"
                        " VALUES (?, ?, ?, ?, ?, ?, ?)",
                        (section.qualified_name, section.body, repo_id, file_id_,
                         rel_path, section.start_line, section.end_line),
                    )
                    written += 1
        return written

    def delete_for_files(self, file_ids: set[FileId]) -> None:
        if not file_ids:
            return
        with self.db.transaction() as conn:
            for file_id_ in file_ids:
                conn.execute("DELETE FROM doc_chunks WHERE file_id = ?", (file_id_,))

    def clear(self, repo_id: RepoId) -> None:
        with self.db.transaction() as conn:
            conn.execute("DELETE FROM doc_chunks WHERE repo_id = ?", (repo_id,))

    def count(self, repo_id: RepoId) -> int:
        row = self.db.connection.execute(
            "SELECT COUNT(*) c FROM doc_chunks WHERE repo_id = ?", (repo_id,)
        ).fetchone()
        return int(row["c"]) if row else 0

    def search(self, repo_id: RepoId, query: str, limit: int = 6) -> list[DocHit]:
        match = to_fts_query(query)
        if not match:
            return []
        try:
            rows = self.db.connection.execute(
                "SELECT rel_path, heading, start_line, end_line, body,"
                "       bm25(doc_chunks, 4.0, 1.0) AS score"
                "  FROM doc_chunks"
                " WHERE doc_chunks MATCH ? AND repo_id = ?"
                " ORDER BY score LIMIT ?",
                (match, repo_id, limit),
            ).fetchall()
        except Exception:            # a malformed MATCH, or the table not yet migrated
            return []
        return [
            DocHit(
                rel_path=row["rel_path"], heading=row["heading"],
                start_line=int(row["start_line"]), end_line=int(row["end_line"]),
                body=row["body"], score=float(row["score"]),
            )
            for row in rows
        ]
