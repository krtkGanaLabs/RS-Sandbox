"""Index orchestration: scan -> diff -> parse -> persist -> resolve -> graph.

Runs in a background thread owned by ``services.indexing_service``. Progress is
written to ``index_runs`` after every stage so the UI shows real numbers instead
of a spinner, and so a crashed run leaves a readable record of how far it got.

Whole-repository resolution is deliberate: call and inheritance resolution needs
every symbol in the repository, so V1 re-resolves the full symbol index even when
only a few files changed. Parsing is incremental (hash-based); resolution is not.
That is the right trade for V1 - parsing dominates the cost, and a partial
resolution pass would silently produce wrong edges.
"""

from __future__ import annotations

import time
from collections.abc import Callable
from concurrent.futures import ThreadPoolExecutor
from dataclasses import dataclass
from pathlib import Path
from typing import Any

from redsquirrel.config import IndexSettings
from redsquirrel.domain.ids import FileId, RepoId, symbol_id
from redsquirrel.domain.ir import ParsedFile
from redsquirrel.domain.models import IndexStatus, ParseStatus, Repository, Symbol, SymbolKind
from redsquirrel.errors import GraphUnavailable
from redsquirrel.graph.sqlite_backend import SqliteGraphWriter
from redsquirrel.ingest.ignore import IgnoreRules
from redsquirrel.ingest.parsers.base import ParserBackend, get_parser
from redsquirrel.ingest.resolver import Resolver
from redsquirrel.ingest.scanner import RepositoryScanner, decode_source
from redsquirrel.logging import get_logger
from redsquirrel.storage.repositories.file_repo import FileDao
from redsquirrel.storage.repositories.index_repo import IndexRunDao
from redsquirrel.storage.repositories.symbol_repo import SymbolDao

log = get_logger(__name__)

ProgressFn = Callable[[str, dict[str, int]], None]


@dataclass(slots=True)
class IndexOptions:
    full: bool = False
    """Re-parse every file and rebuild the repository subgraph from scratch."""
    max_files: int | None = None


class IndexPipeline:
    def __init__(
        self,
        settings: IndexSettings,
        files: FileDao,
        symbols: SymbolDao,
        runs: IndexRunDao,
        writer: SqliteGraphWriter,
        references: Any = None,
        profiles: Any = None,
        docs: Any = None,
    ) -> None:
        self.settings = settings
        self.files = files
        self.symbols = symbols
        self.runs = runs
        self.writer = writer
        self.references = references
        self.profiles = profiles
        self.docs = docs

    def run(
        self, repo: Repository, options: IndexOptions | None = None, progress: ProgressFn | None = None
    ) -> None:
        options = options or IndexOptions()
        emit = progress or (lambda stage, stats: None)
        run = self.runs.start(repo.id, self.settings.parser_backend)
        started = time.monotonic()
        try:
            root = Path(repo.root_path)
            parser = get_parser(self.settings.parser_backend, root=root)
            # Per-stage timing. Without it, "indexing is slow" is unactionable:
            # the first scale run of this pipeline spent almost all of its time
            # in one accidentally quadratic helper, and nothing in the logs
            # would have said so.
            timings: dict[str, float] = {}
            mark = time.monotonic()

            def stage_done(name: str) -> None:
                nonlocal mark
                now = time.monotonic()
                timings[name] = now - mark
                mark = now

            # 1. scan -------------------------------------------------------
            self.runs.update(run.id, status=IndexStatus.SCANNING)
            emit("scanning", {})
            rules = IgnoreRules(self.settings.include_globs,
                                self.settings.exclude_dirs,
                                self.settings.exclude_globs,
                                self.settings.doc_globs)
            scanner = RepositoryScanner(rules, self.settings.max_file_bytes)
            scan = scanner.scan(repo.id, root)
            if options.max_files:
                scan.files = scan.files[: options.max_files]
            self.files.bulk_upsert(scan.files)
            present = {f.id for f in scan.files}
            self.files.delete_missing(repo.id, present)
            self.runs.update(run.id, files_total=len(scan.files))
            emit("scanned", {"files": len(scan.files)})
            stage_done("scan")

            # 2. decide what to parse --------------------------------------
            #
            # Documents are separated here rather than filtered downstream: they
            # have no translation unit, no symbols the resolver understands and
            # no place in the graph, so every stage after this one would need
            # its own exclusion. One split, once.
            from redsquirrel.ingest.ignore import is_document

            code_files = [f for f in scan.files if not is_document(f.language)]
            doc_files = [f for f in scan.files if is_document(f.language)]

            graph_ok = True
            if options.full:
                targets = list(code_files)
                try:
                    self.writer.drop_repository(repo.id)
                except GraphUnavailable as exc:
                    log.warning("graph unavailable, indexing without it: %s", exc)
                    graph_ok = False
            else:
                changed = self.files.stale_or_new(repo.id, {f.id: f.sha256 for f in scan.files})
                targets = [f for f in code_files if f.id in changed]
            log.info("indexing %s: %d files, %d to parse", repo.name, len(scan.files), len(targets))

            # 3. parse ------------------------------------------------------
            self.runs.update(run.id, status=IndexStatus.PARSING)
            parsed, failed = self._parse_all(root, targets, parser, emit)
            self.runs.update(run.id, files_parsed=len(parsed), files_failed=failed)
            stage_done("parse")

            # 4. persist symbols to SQLite ---------------------------------
            file_ids = {f.rel_path: f.id for f in scan.files}
            symbol_total = self._persist_symbols(repo.id, parsed, file_ids)
            self.runs.update(run.id, symbols_written=symbol_total)
            stage_done("persist_symbols")

            # 4b. index documents -------------------------------------------
            # After symbols, because heading rows go into the same table and the
            # same replace-per-file contract; before resolution, because nothing
            # in resolution or the graph looks at them.
            if doc_files:
                doc_targets = doc_files if options.full else [
                    f for f in doc_files
                    if f.id in self.files.stale_or_new(
                        repo.id, {f.id: f.sha256 for f in doc_files})
                ]
                try:
                    headings, chunks = self._persist_documents(repo.id, root, doc_targets)
                    stage_done("documents")
                    log.info("  documents: %d file(s), %d heading(s), %d chunk(s)",
                             len(doc_targets), headings, chunks)
                    emit("documents", {"files": len(doc_targets), "sections": headings})
                except Exception as exc:              # never fail an index over a README
                    log.warning("document indexing failed, code index is unaffected: %s", exc)

            # 5. resolve ----------------------------------------------------
            self.runs.update(run.id, status=IndexStatus.RESOLVING)
            emit("resolving", {"files": len(parsed)})
            # Files not re-parsed this run still need to be in the symbol index,
            # so an incremental run reloads their symbols from SQLite as IR.
            full_ir = self._merge_with_stored(repo.id, parsed, code_files)
            resolver = Resolver(repo.id)
            index = resolver.build_index(full_ir, file_ids)
            graph = resolver.resolve(full_ir, index)
            stage_done("resolve")

            # 6. write graph ------------------------------------------------
            # The graph is an enhancement, not a prerequisite. Without it you
            # lose relationship answers; symbol search, retrieval, chat and the
            # change flow are unaffected, so a graph failure degrades the tool
            # rather than blocking it.
            from redsquirrel.graph.base import WriteCounts

            nodes = edges = WriteCounts()
            if graph_ok:
                self.runs.update(run.id, status=IndexStatus.WRITING_GRAPH)
                emit("writing_graph", {"nodes": len(graph.functions) + len(graph.classes)})
                try:
                    nodes = self.writer.write_nodes(
                        graph.files, graph.classes, graph.functions, graph.method_links
                    )
                    edges = self.writer.write_edges(
                        graph.calls, graph.inherits, graph.includes
                    )
                    self.runs.update(run.id, edges_written=edges.edges)
                    stage_done("write_graph")
                    if self.references is not None:
                        # A full run resolved every file, so the whole reference
                        # set is authoritative and is replaced wholesale. An
                        # incremental run did not: files it did not re-parse
                        # contribute no call sites and no type mentions, so
                        # replacing everything from that result would delete
                        # their references outright rather than leave them
                        # stale. Scope the rewrite to what was actually parsed.
                        if options.full:
                            self.references.replace_for_repo(repo.id, graph.references)
                        else:
                            reparsed = {
                                file_ids[rel_path] for rel_path in parsed
                                if rel_path in file_ids
                            }
                            self.references.replace_for_files(
                                repo.id, reparsed, graph.references
                            )
                        stage_done("write_references")
                except GraphUnavailable as exc:
                    log.warning("graph write failed, index is still usable: %s", exc)
                    graph_ok = False
            if not graph_ok:
                emit("graph_skipped", {})

            # 7. understand the repository ----------------------------------
            # Once, here, rather than per question. Sections whose inputs have
            # not changed are left alone, so this is usually near-free on a
            # re-index and is never on the path of a question.
            if self.profiles is not None:
                try:
                    stats = self._refresh_profile(repo.id, root)
                    stage_done("profile")
                    log.info("  profile: %d rebuilt, %d unchanged",
                             stats[0], stats[1])
                except Exception as exc:                       # never fail an index
                    log.warning("profile refresh failed, index is unaffected: %s", exc)

            self.runs.finish(run.id, IndexStatus.COMPLETED)
            log.info(
                "indexed %s in %.1fs: %d nodes, %d edges, %d unresolved calls",
                repo.name, time.monotonic() - started, nodes.nodes, edges.edges,
                graph.unresolved_calls,
            )
            log.info("  stages: %s", "  ".join(
                f"{k}={v:.1f}s" for k, v in timings.items()))
            emit("completed", {"nodes": nodes.nodes, "edges": edges.edges})
        except Exception as exc:
            log.exception("index run failed")
            self.runs.finish(run.id, IndexStatus.FAILED, error=str(exc))
            raise

    # ---------------------------------------------------------------- stages
    def _parse_all(
        self, root: Path, targets: list, parser: ParserBackend, emit: ProgressFn
    ) -> tuple[dict[str, ParsedFile], int]:
        parsed: dict[str, ParsedFile] = {}
        failed = 0
        workers = self.settings.worker_threads or None

        def work(sf) -> tuple[str, ParsedFile | None, str | None]:  # type: ignore[no-untyped-def]
            try:
                data = (root / sf.rel_path).read_bytes()
                return sf.rel_path, parser.parse(sf.rel_path, data, sf.language), None
            except Exception as exc:  # one bad file must not fail the run
                return sf.rel_path, None, str(exc)

        by_path = {t.rel_path: t for t in targets}
        statuses: list[tuple] = []
        with ThreadPoolExecutor(max_workers=workers) as pool:
            for i, (rel_path, pf, err) in enumerate(pool.map(work, targets), start=1):
                target = by_path[rel_path]
                if pf is None:
                    failed += 1
                    statuses.append((target.id, ParseStatus.FAILED, err))
                    continue
                parsed[rel_path] = pf
                statuses.append((
                    target.id,
                    ParseStatus.PARTIAL if pf.has_errors else ParseStatus.OK,
                    pf.diagnostics[0].message if pf.has_errors else None,
                ))
                if i % 200 == 0:
                    emit("parsing", {"done": i, "total": len(targets)})
        # Written once rather than per file: see FileDao.set_status_bulk.
        self.files.set_status_bulk(statuses)
        return parsed, failed

    def _persist_symbols(
        self, repo_id: RepoId, parsed: dict[str, ParsedFile], file_ids: dict[str, FileId]
    ) -> int:
        batches: list[tuple[FileId, list[Symbol]]] = []
        for rel_path, pf in parsed.items():
            fid = file_ids[rel_path]
            batches.append((fid, [
                Symbol(
                    id=symbol_id(fid, s.qualified_name, s.kind.value, s.span.start_line),
                    repo_id=repo_id, file_id=fid, kind=s.kind, name=s.name,
                    qualified_name=s.qualified_name, start_line=s.span.start_line,
                    end_line=s.span.end_line, signature=s.signature,
                )
                for s in pf.symbols
            ]))
        return self.symbols.replace_for_files(batches)

    def _persist_documents(
        self, repo_id: RepoId, root: Path, targets: list
    ) -> tuple[int, int]:
        """Headings become symbols; sections become searchable chunks.

        Headings are written to ``symbols`` deliberately rather than to a table
        of their own. That single decision is what makes a document heading
        searchable by the existing FTS index, sliceable by the existing range
        reader, listable by the existing outline endpoint and citable by the
        existing citation shape - none of which had to learn what a document is.
        """
        from redsquirrel.domain.ids import symbol_id
        from redsquirrel.domain.models import ParseStatus, Symbol, SymbolKind
        from redsquirrel.ingest.documents import split_document
        from redsquirrel.ingest.scanner import decode_source

        symbol_batches: list[tuple[FileId, list[Symbol]]] = []
        chunk_batches: list[tuple[FileId, str, list]] = []
        statuses: list[tuple[FileId, ParseStatus, str | None]] = []
        headings = 0
        for sf in targets:
            path = root / sf.rel_path
            try:
                if sf.size_bytes > self.settings.doc_max_bytes:
                    statuses.append((sf.id, ParseStatus.SKIPPED, "document over doc_max_bytes"))
                    symbol_batches.append((sf.id, []))
                    chunk_batches.append((sf.id, sf.rel_path, []))
                    continue
                text = decode_source(path.read_bytes())
            except OSError as exc:
                statuses.append((sf.id, ParseStatus.FAILED, str(exc)))
                continue
            sections = split_document(text, sf.rel_path, sf.language)
            symbol_batches.append((sf.id, [
                Symbol(
                    id=symbol_id(sf.id, section.qualified_name, "section", section.start_line),
                    repo_id=repo_id, file_id=sf.id, kind=SymbolKind.SECTION,
                    name=section.heading, qualified_name=section.qualified_name,
                    start_line=section.start_line, end_line=section.end_line,
                    signature=f"{sf.rel_path}#{section.qualified_name}",
                )
                for section in sections
            ]))
            chunk_batches.append((sf.id, sf.rel_path, sections))
            headings += len(sections)
            statuses.append((sf.id, ParseStatus.OK, None))

        self.symbols.replace_for_files(symbol_batches)
        if statuses:
            self.files.set_status_bulk(statuses)
        chunks = 0
        if self.docs is not None:
            chunks = self.docs.replace_for_files(repo_id, chunk_batches)
        return headings, chunks

    def _refresh_profile(self, repo_id: RepoId, root: Path) -> tuple[int, int]:
        """Rebuild only the profile sections whose inputs moved.

        The comparison is a hash, not a timestamp: a file touched by a checkout
        has a new mtime and identical content, and rebuilding on that would make
        every `git pull` pay for a full documentation read.
        """
        from redsquirrel.ingest.profile import RepositoryProfiler

        profiler = RepositoryProfiler(self.files, self.symbols)
        known = self.profiles.hashes(repo_id)
        rebuilt = unchanged = 0
        for section in profiler.build(repo_id, root):
            if known.get(section.name) == section.source_hash:
                unchanged += 1
                continue
            self.profiles.upsert(repo_id, section.name, section.source_hash,
                                 section.content, section.tokens, section.sources)
            rebuilt += 1
        return rebuilt, unchanged

    def _merge_with_stored(
        self, repo_id: RepoId, parsed: dict[str, ParsedFile], all_files: list
    ) -> dict[str, ParsedFile]:
        """Rehydrate unparsed files' symbols from SQLite so resolution sees the
        whole repository. Call sites and includes are *not* rehydrated - they are
        not stored - so an incremental run resolves edges only for changed files.
        Full edge accuracy requires ``IndexOptions(full=True)``; the UI surfaces
        this as 'incremental index' versus 'full rebuild'."""
        merged = dict(parsed)
        for sf in all_files:
            if sf.rel_path in merged:
                continue
            stored = self.symbols.for_file(sf.id)
            if not stored:
                continue
            pf = ParsedFile(rel_path=sf.rel_path, language=sf.language,
                            backend="sqlite-cache", parser_version="0")
            from redsquirrel.domain.ir import SourceSpan, SymbolIR

            pf.symbols = [
                SymbolIR(
                    kind=SymbolKind(s.kind), name=s.name, qualified_name=s.qualified_name,
                    span=SourceSpan(s.start_line, 0, s.end_line, 0),
                    signature=s.signature, is_definition=True,
                )
                for s in stored
            ]
            merged[sf.rel_path] = pf
        return merged
