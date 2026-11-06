"""Open, list and inspect repositories."""

from __future__ import annotations

from pathlib import Path
from typing import Any

from redsquirrel.domain.ids import RepoId
from redsquirrel.domain.models import Repository
from redsquirrel.errors import RepositoryNotFound
from redsquirrel.logging import get_logger
from redsquirrel.storage.repositories.file_repo import FileDao
from redsquirrel.storage.repositories.repo_repo import RepositoryDao
from redsquirrel.storage.repositories.symbol_repo import SymbolDao

log = get_logger(__name__)


class RepositoryService:
    def __init__(self, repos: RepositoryDao, files: FileDao, symbols: SymbolDao) -> None:
        self.repos = repos
        self.files = files
        self.symbols = symbols

    def open(self, root_path: str, name: str | None = None) -> Repository:
        root = Path(root_path).expanduser()
        if not root.is_dir():
            raise RepositoryNotFound(f"{root_path!r} is not a directory")
        resolved = root.resolve()
        return self.repos.upsert(name or resolved.name, str(resolved))

    def get(self, repo_id: RepoId) -> Repository:
        repo = self.repos.get(repo_id)
        if repo is None:
            raise RepositoryNotFound(f"unknown repository {repo_id}")
        return repo

    def root(self, repo_id: RepoId) -> Path:
        """The on-disk root, exactly as resolved when the repository was opened."""
        return Path(self.get(repo_id).root_path)

    def list(self) -> list[Repository]:
        return self.repos.list()

    def tree(self, repo_id: RepoId, prefix: str = "", limit: int = 2000) -> list[dict[str, Any]]:
        """Flat file list for the explorer panel. The UI builds the tree; the
        backend does not need a nested structure and a flat list is far cheaper
        to diff on refresh."""
        return [
            {"rel_path": f.rel_path, "language": f.language.value,
             "size_bytes": f.size_bytes, "parse_status": f.parse_status.value}
            for f in self.files.list(repo_id, prefix or None, limit)
        ]

    def summary(self, repo_id: RepoId) -> dict[str, Any]:
        repo = self.get(repo_id)
        return {
            "id": repo.id, "name": repo.name, "root_path": repo.root_path,
            "parser_backend": repo.parser_backend,
            "last_indexed_at": repo.last_indexed_at.isoformat() if repo.last_indexed_at else None,
            "files": self.files.count(repo_id),
            "symbols": self.symbols.count(repo_id),
        }
