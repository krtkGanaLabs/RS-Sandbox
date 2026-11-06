"""Run the index pipeline in the background, one run at a time per repository."""

from __future__ import annotations

import threading
from typing import Any

from redsquirrel.config import Settings
from redsquirrel.domain.ids import RepoId
from redsquirrel.errors import IndexingInProgress
from redsquirrel.graph.sqlite_backend import SqliteGraphClient, SqliteGraphWriter
from redsquirrel.ingest.pipeline import IndexOptions, IndexPipeline
from redsquirrel.logging import get_logger
from redsquirrel.storage.repositories.file_repo import FileDao
from redsquirrel.storage.repositories.index_repo import IndexRunDao
from redsquirrel.storage.repositories.repo_repo import RepositoryDao
from redsquirrel.storage.repositories.reference_repo import ReferenceDao
from redsquirrel.storage.repositories.symbol_repo import SymbolDao

log = get_logger(__name__)


class IndexingService:
    """One worker thread per repository.

    A thread rather than a process pool or a task queue: indexing is I/O and
    parser bound, the pipeline already parallelises parsing internally, and a
    single local user cannot generate enough concurrency to justify the
    operational weight of a queue.
    """

    def __init__(
        self, settings: Settings, repos: RepositoryDao, files: FileDao, symbols: SymbolDao,
        runs: IndexRunDao, writer: SqliteGraphWriter, graph_client: SqliteGraphClient,
        references: ReferenceDao | None = None,
        profiles: Any = None,
        docs: Any = None,
    ) -> None:
        self.settings = settings
        self.repos = repos
        self.files = files
        self.symbols = symbols
        self.runs = runs
        self.writer = writer
        self.graph_client = graph_client
        self._threads: dict[str, threading.Thread] = {}
        self._lock = threading.Lock()
        self._progress: dict[str, dict[str, Any]] = {}
        self.references = references
        self.profiles = profiles
        self.docs = docs


    def start(self, repo_id: RepoId, full: bool = False, max_files: int | None = None) -> str:
        with self._lock:
            existing = self._threads.get(repo_id)
            if existing and existing.is_alive():
                raise IndexingInProgress(f"repository {repo_id} is already being indexed")

            repo = self.repos.get(repo_id)
            if repo is None:
                raise KeyError(f"unknown repository {repo_id}")

            try:
                self.graph_client.ensure_schema()
            except Exception as exc:
                log.warning("graph unavailable, indexing without it: %s", exc)
            pipeline = IndexPipeline(
                self.settings.index, self.files, self.symbols, self.runs, self.writer,
                references=self.references, profiles=self.profiles,
                docs=self.docs,
            )

            def progress(stage: str, stats: dict[str, int]) -> None:
                self._progress[repo_id] = {"stage": stage, **stats}

            def work() -> None:
                try:
                    pipeline.run(repo, IndexOptions(full=full, max_files=max_files), progress)
                    self.repos.mark_indexed(repo_id)
                    self._rebuild_atlas(repo_id)
                except Exception:
                    log.exception("indexing failed for %s", repo.name)

            thread = threading.Thread(target=work, name=f"index-{repo.name}", daemon=True)
            self._threads[repo_id] = thread
            self._progress[repo_id] = {"stage": "queued"}
            thread.start()
            return repo_id

    def _rebuild_atlas(self, repo_id: RepoId) -> None:
        """The atlas follows the index; a failure here never fails the index run."""
        from redsquirrel.graph.atlas import build_atlas, save_atlas

        try:
            save_atlas(self.files.db, repo_id, build_atlas(
                self.files.db, repo_id, self.settings.retrieval.min_edge_confidence))
        except Exception:  # noqa: BLE001
            log.exception("atlas rebuild failed for %s", repo_id)

    def status(self, repo_id: RepoId) -> dict[str, Any]:
        run = self.runs.latest(repo_id)
        thread = self._threads.get(repo_id)
        return {
            "running": bool(thread and thread.is_alive()),
            "progress": self._progress.get(repo_id, {}),
            "run": None if run is None else {
                "id": run.id, "status": run.status.value, "backend": run.backend,
                "files_total": run.files_total, "files_parsed": run.files_parsed,
                "files_failed": run.files_failed, "symbols_written": run.symbols_written,
                "edges_written": run.edges_written, "error": run.error,
                "started_at": run.started_at.isoformat(),
                "finished_at": run.finished_at.isoformat() if run.finished_at else None,
            },
        }
