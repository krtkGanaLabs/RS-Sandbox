from __future__ import annotations

from redsquirrel.domain.ids import RepoId, repo_id
from redsquirrel.domain.models import Repository
from redsquirrel.storage.engine import Database
from redsquirrel.storage.repositories._common import from_db, now, to_db


class RepositoryDao:
    def __init__(self, db: Database) -> None:
        self.db = db

    def upsert(self, name: str, root_path: str, parser_backend: str = "treesitter") -> Repository:
        rid = repo_id(root_path)
        created = now()
        self.db.connection.execute(
            """INSERT INTO repositories(id, name, root_path, parser_backend, created_at)
               VALUES (?,?,?,?,?)
               ON CONFLICT(id) DO UPDATE SET name=excluded.name,
                                             parser_backend=excluded.parser_backend""",
            # Stored verbatim: this is a real filesystem path and must round-trip
            # exactly. Only the *id* is derived from the normalised form, so the
            # same repository reached by two spellings is still one repository.
            (rid, name, root_path, parser_backend, to_db(created)),
        )
        found = self.get(rid)
        assert found is not None
        return found

    def get(self, rid: RepoId) -> Repository | None:
        row = self.db.connection.execute(
            "SELECT * FROM repositories WHERE id = ?", (rid,)
        ).fetchone()
        return self._map(row) if row else None

    def list(self) -> list[Repository]:
        rows = self.db.connection.execute(
            "SELECT * FROM repositories ORDER BY created_at DESC"
        ).fetchall()
        return [self._map(r) for r in rows]

    def mark_indexed(self, rid: RepoId) -> None:
        self.db.connection.execute(
            "UPDATE repositories SET last_indexed_at = ? WHERE id = ?", (to_db(now()), rid)
        )

    def delete(self, rid: RepoId) -> None:
        self.db.connection.execute("DELETE FROM repositories WHERE id = ?", (rid,))

    @staticmethod
    def _map(row) -> Repository:  # type: ignore[no-untyped-def]
        return Repository(
            id=RepoId(row["id"]),
            name=row["name"],
            root_path=row["root_path"],
            parser_backend=row["parser_backend"],
            created_at=from_db(row["created_at"]),  # type: ignore[arg-type]
            last_indexed_at=from_db(row["last_indexed_at"]),
        )
