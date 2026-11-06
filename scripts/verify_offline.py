"""Offline structural verification.

Runs the checks that need no third-party packages: syntax, the layering rule,
the SQLite migration, and the change-safety guarantees. Everything requiring
tree-sitter, FastAPI or LangGraph is reported as deferred to `pytest`.
"""

from __future__ import annotations

import ast
import py_compile
import sys
import tempfile
from contextlib import closing
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
SRC = ROOT / "src"
sys.path.insert(0, str(SRC))

PASS, FAIL = [], []


def check(name):
    def deco(fn):
        try:
            fn()
            PASS.append(name)
        except Exception as exc:
            FAIL.append(f"{name}: {type(exc).__name__}: {exc}")
        return fn
    return deco


# 1 ------------------------------------------------------------------ syntax
@check("every module compiles")
def _syntax():
    for path in sorted(SRC.rglob("*.py")) + sorted((ROOT / "tests").rglob("*.py")):
        py_compile.compile(str(path), doraise=True, cfile=tempfile.mktemp())


# 2 ----------------------------------------------------------------- layering
LAYERS = [("domain",), ("config", "errors", "logging"), ("storage", "graph", "llm"),
          ("ingest", "retrieval", "changes", "observability"), ("agent",), ("services",),
          ("api", "cli")]
RANK = {m: i for i, g in enumerate(LAYERS) for m in g}


def _imports(path: Path) -> list[str]:
    out = []
    for node in ast.walk(ast.parse(path.read_text(encoding="utf-8"))):
        if isinstance(node, ast.ImportFrom) and node.module and node.module.startswith("cairn."):
            out.append(node.module.split(".")[1])
        elif isinstance(node, ast.Import):
            out += [a.name.split(".")[1] for a in node.names if a.name.startswith("cairn.")]
    return out


@check("no upward imports across layers")
def _layering():
    violations = []
    for path in sorted((SRC / "cairn").rglob("*.py")):
        rel = path.relative_to(SRC / "cairn")
        top = rel.parts[0] if len(rel.parts) > 1 else rel.stem
        if top not in RANK:
            continue
        for imp in _imports(path):
            if imp in RANK and RANK[imp] > RANK[top]:
                violations.append(f"{rel} ({top}) -> cairn.{imp}")
    assert not violations, "upward imports: " + "; ".join(violations)


@check("domain layer imports only the stdlib")
def _domain_pure():
    bad = []
    for path in (SRC / "cairn" / "domain").rglob("*.py"):
        bad += [f"{path.name} -> cairn.{i}" for i in _imports(path) if i != "domain"]
    assert not bad, "; ".join(bad)


# 3 ------------------------------------------------------------------ ids
@check("path ids are Windows-safe and deterministic")
def _ids():
    from cairn.domain.ids import file_id, normalise_path, repo_id, symbol_id
    assert normalise_path("Src\\Core\\Foo.cpp") == "src/core/foo.cpp"
    assert repo_id("C:/work/engine") == repo_id("C:\\work\\Engine")
    r = repo_id("C:/x")
    assert file_id(r, "a.cpp") != file_id(r, "b.cpp")
    f = file_id(r, "a.cpp")
    assert symbol_id(f, "Foo::bar", "method", 10) != symbol_id(f, "Foo::bar", "method", 40)


# 4 -------------------------------------------------------------- migration
@check("sqlite migration applies and is idempotent")
def _migration():
    from cairn.storage.engine import Database
    from cairn.storage.migrator import migrate
    with tempfile.TemporaryDirectory() as tmp, closing(Database(Path(tmp) / "t.db")) as db:
        first = migrate(db)
        assert first, "no migrations applied"
        assert migrate(db) == [], "re-running migrations must be a no-op"
        tables = {r["name"] for r in db.connection.execute(
            "SELECT name FROM sqlite_master WHERE type='table'")}
        for t in ("repositories", "files", "symbols", "conversations", "messages",
                  "change_proposals", "proposal_files", "traces", "trace_steps", "index_runs"):
            assert t in tables, f"missing table {t}"


@check("storage round-trip: files, symbols, FTS, chat")
def _storage():
    from cairn.domain.ids import file_id
    from cairn.domain.models import Language, Role, SourceFile, Symbol, SymbolKind
    from cairn.storage.engine import Database
    from cairn.storage.migrator import migrate
    from cairn.storage.repositories.chat_repo import ChatDao
    from cairn.storage.repositories.file_repo import FileDao
    from cairn.storage.repositories.repo_repo import RepositoryDao
    from cairn.storage.repositories.symbol_repo import SymbolDao

    with tempfile.TemporaryDirectory() as tmp, closing(Database(Path(tmp) / "t.db")) as db:
        migrate(db)
        repo = RepositoryDao(db).upsert("engine", "C:/work/engine")
        files, symbols = FileDao(db), SymbolDao(db)
        fid = file_id(repo.id, "core/session.cpp")
        files.bulk_upsert([SourceFile(id=fid, repo_id=repo.id, rel_path="core/session.cpp",
                                      language=Language.CPP, size_bytes=1, sha256="aaa", mtime_ns=1)])
        assert files.stale_or_new(repo.id, {fid: "aaa"}) == set()
        assert files.stale_or_new(repo.id, {fid: "bbb"}) == {fid}

        symbols.replace_for_file(fid, [Symbol(
            id="s1", repo_id=repo.id, file_id=fid, kind=SymbolKind.METHOD, name="reconnect",
            qualified_name="net::SessionManager::reconnect", start_line=5, end_line=9,
            signature="void reconnect()")])
        symbols.replace_for_file(fid, [Symbol(
            id="s1", repo_id=repo.id, file_id=fid, kind=SymbolKind.METHOD, name="reconnect",
            qualified_name="net::SessionManager::reconnect", start_line=5, end_line=9,
            signature="void reconnect()")])
        assert symbols.count(repo.id) == 1, "re-parsing a file must replace, not duplicate"
        hits = symbols.search(repo.id, '"reconn"*')
        assert hits and hits[0][0].name == "reconnect", "FTS trigger did not mirror the row"

        chat = ChatDao(db)
        conv = chat.create_conversation(repo.id, "t")
        chat.add_message(conv.id, Role.USER, "q")
        chat.add_message(conv.id, Role.ASSISTANT, "a")
        assert [m.role.value for m in chat.messages(conv.id)] == ["user", "assistant"]


# 5 -------------------------------------------------------------- diff/apply
@check("diff engine counts and renders")
def _differ():
    from cairn.changes.differ import make_diff
    d = make_diff("a.cpp", "int a = 1;\nint b = 2;\n", "int a = 1;\nint b = 3;\n")
    assert d.lines_added == 1 and d.lines_removed == 1
    assert "int b = 3;" in d.unified and d.hunks


@check("path containment refuses traversal")
def _containment():
    from cairn.errors import PathEscapesRepository
    from cairn.retrieval.slicer import safe_join
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp) / "repo"
        root.mkdir()
        try:
            safe_join(root, "../secret.txt")
        except PathEscapesRepository:
            return
        raise AssertionError("traversal was not refused")


@check("change safety: draft cannot apply, stale refuses, revert restores")
def _change_safety():
    from cairn.changes.apply_service import ApplyService
    from cairn.changes.proposal_service import ProposalService, extract_code_block
    from cairn.errors import ApprovalRequired, ProposalStale
    from cairn.storage.engine import Database
    from cairn.storage.migrator import migrate
    from cairn.storage.repositories.chat_repo import ChatDao
    from cairn.storage.repositories.proposal_repo import ProposalDao
    from cairn.storage.repositories.repo_repo import RepositoryDao

    assert extract_code_block("I need the header first.") is None
    assert extract_code_block("x\n```cpp\nint x;\n```") == "int x;"

    with tempfile.TemporaryDirectory() as tmp, closing(Database(Path(tmp) / "t.db")) as db:
        base = Path(tmp)
        migrate(db)
        root = base / "repo"
        root.mkdir()
        (root / "a.cpp").write_text("int a = 1;\n", encoding="utf-8")
        repo = RepositoryDao(db).upsert("r", str(root))
        conv = ChatDao(db).create_conversation(repo.id, "t")
        dao = ProposalDao(db)
        proposals, applier = ProposalService(dao), ApplyService(dao, base / "backups")

        p = proposals.create(repo.id, conv.id, root, "a.cpp", "int a = 2;\n", "bump")
        try:
            applier.apply(p.id, root)
            raise AssertionError("a DRAFT proposal was applied")
        except ApprovalRequired:
            pass
        assert (root / "a.cpp").read_text() == "int a = 1;\n", "disk touched without approval"

        applier.approve(p.id)
        applied = applier.apply(p.id, root)
        assert (root / "a.cpp").read_text() == "int a = 2;\n"
        assert applied.applied_backup_dir and (Path(applied.applied_backup_dir) / "a.cpp").exists()

        p2 = proposals.create(repo.id, conv.id, root, "a.cpp", "int a = 3;\n", "again")
        applier.approve(p2.id)
        (root / "a.cpp").write_text("int a = 99; // user edit\n", encoding="utf-8")
        try:
            applier.apply(p2.id, root)
            raise AssertionError("stale proposal clobbered a user edit")
        except ProposalStale:
            pass
        assert "99" in (root / "a.cpp").read_text()

        applier.revert(p.id, root)
        assert (root / "a.cpp").read_text() == "int a = 1;\n", "revert did not restore the backup"


# 6 -------------------------------------------------------------- routing
@check("agent routing: only approve reaches disk")
def _routing():
    from cairn.agent.graph import (_route_after_approval, _route_after_context,
                                 _route_after_propose, _route_after_seed)
    from cairn.agent.state import APPROVE, REJECT, REVISE
    assert _route_after_seed({"needs_graph": False}) == "build_context"
    assert _route_after_context({"intent": "modify"}) == "propose_change"
    assert _route_after_context({"intent": "explain"}) == "answer"
    assert _route_after_propose({"error": "no_code_block"}) == "finalize"
    assert _route_after_propose({}) == "finalize"
    assert _route_after_propose({"proposal_id": "p"}) == "await_approval"
    assert _route_after_approval({"decision": APPROVE}) == "apply_change"
    assert _route_after_approval({"decision": REJECT}) == "finalize"
    assert _route_after_approval({"decision": REVISE, "revision_count": 1}) == "propose_change"
    assert _route_after_approval({"decision": REVISE, "revision_count": 2}) == "finalize"
    assert _route_after_approval({}) == "finalize"
    assert _route_after_approval({"decision": "junk"}) == "finalize"


@check("intent heuristics")
def _intent():
    from cairn.agent.nodes.classify_intent import _heuristic
    assert _heuristic("please refactor SessionManager::reconnect") == "modify"
    assert _heuristic("what calls SessionManager::send?") == "trace"
    assert _heuristic("where is Transport defined") == "locate"
    assert _heuristic("how does the retry logic behave") is None


@check("the cairn package has no network capability")
def _no_network_capability():
    forbidden = {"socket", "httpx", "requests", "urllib.request", "fastapi", "uvicorn"}
    for path in (SRC / "cairn").rglob("*.py"):
        tree = ast.parse(path.read_text(encoding="utf-8"))
        imports = {
            node.module
            for node in ast.walk(tree)
            if isinstance(node, ast.ImportFrom) and node.module
        }
        imports.update(
            alias.name
            for node in ast.walk(tree)
            if isinstance(node, ast.Import)
            for alias in node.names
        )
        found = imports.intersection(forbidden)
        assert not found, f"{path.relative_to(SRC)} imports {sorted(found)}"


@check("context rendering is plain text with confidences")
def _render():
    from cairn.domain.ids import FileId
    from cairn.domain.retrieval import ChunkSource, CodeChunk, ContextBundle, GraphFact
    from cairn.retrieval.context_builder import render_context
    out = render_context(ContextBundle(
        chunks=[CodeChunk(file_id=FileId("f"), rel_path="a.cpp", start_line=1, end_line=2,
                          text="     1 | int a;", source=ChunkSource.LEXICAL)],
        facts=[GraphFact("A::run", "CALLS", "B::step", confidence=0.7)],
        dropped_chunks=2))
    assert "A::run CALLS B::step (confidence 0.70)" in out
    assert "a.cpp:1-2" in out and "2 further excerpt" in out



@check("repository root path round-trips (regression: Unix absolute paths)")
def _root_path_roundtrip():
    import tempfile
    from pathlib import Path as P
    from cairn.storage.engine import Database
    from cairn.storage.migrator import migrate
    from cairn.storage.repositories.repo_repo import RepositoryDao
    with tempfile.TemporaryDirectory() as tmp, closing(Database(P(tmp) / "t.db")) as db:
        migrate(db)
        real = str(P(tmp).resolve() / "MyRepo")
        repo = RepositoryDao(db).upsert("MyRepo", real)
        assert repo.root_path == real, (
            f"root_path was mangled: {repo.root_path!r} != {real!r}. "
            "On Unix a stripped leading slash makes every file access fail.")
        assert P(repo.root_path).is_absolute()


@check("file lookup is case-insensitive but preserves stored case")
def _file_case():
    import tempfile
    from pathlib import Path as P
    from cairn.domain.ids import file_id
    from cairn.domain.models import Language, SourceFile
    from cairn.storage.engine import Database
    from cairn.storage.migrator import migrate
    from cairn.storage.repositories.file_repo import FileDao
    from cairn.storage.repositories.repo_repo import RepositoryDao
    with tempfile.TemporaryDirectory() as tmp, closing(Database(P(tmp) / "t.db")) as db:
        migrate(db)
        repo = RepositoryDao(db).upsert("r", "/Users/x/Repo")
        files = FileDao(db)
        stored = "include/minisched/Task.h"
        files.bulk_upsert([SourceFile(
            id=file_id(repo.id, stored), repo_id=repo.id, rel_path=stored,
            language=Language.HEADER, size_bytes=1, sha256="a", mtime_ns=1)])
        for spelling in (stored, stored.lower(), "include\\minisched\\Task.h"):
            found = files.get_by_path(repo.id, spelling)
            assert found is not None, f"lookup failed for {spelling!r}"
            assert found.rel_path == stored, "stored case must be preserved"


@check("recursive traversals are depth-bounded by a literal")
def _recursion_bounds():
    import re
    from cairn.graph.sqlite_backend import REGISTRY
    # Recursion must stop at a constant. A parameterised depth would let a
    # caller ask for an unbounded walk, and SQLite would happily oblige.
    bad = [name for name, q in REGISTRY.items()
           if "RECURSIVE" in q.upper() and not re.search(r"distance\s*<\s*\d+", q)]
    assert not bad, f"recursive queries without a literal depth guard: {bad}"


@check("every registered graph query is reachable and bounded")
def _query_sanity():
    from cairn.graph.sqlite_backend import REGISTRY
    for name, q in REGISTRY.items():
        if name == "repo_stats":
            continue
        assert ":repo_id" in q, f"{name} does not scope to a repository"
        assert "LIMIT" in q.upper(), f"{name} is unbounded"



@check("the configured parser backend is actually registered")
def _parser_registered():
    """Regression: register_parser() lives at the bottom of each backend module,
    so the registry is only populated if something imports them. Nothing did,
    and every index run died with 'none registered'. This check needs neither
    tree-sitter nor libclang installed - registration is import-time only."""
    from cairn.config import Settings
    from cairn.ingest.parsers.base import _REGISTRY
    import cairn.ingest.parsers  # noqa: F401  - triggers registration

    assert _REGISTRY, "parser registry is empty; no backend module was imported"
    wanted = Settings().index.parser_backend
    assert wanted in _REGISTRY, (
        f"default backend {wanted!r} is not registered "
        f"(registered: {sorted(_REGISTRY)})")



@check("sqlite graph backend: 11 queries, recursive traversal, confidence filter")
def _sqlite_graph():
    """The graph layer end to end, with no database server involved - which is
    the entire argument for this backend."""
    import tempfile
    from pathlib import Path as P
    from cairn.domain.ids import file_id, symbol_id
    from cairn.domain.models import Language, SourceFile, Symbol, SymbolKind
    from cairn.graph.sqlite_backend import SqliteGraphQueries, SqliteGraphWriter
    from cairn.storage.engine import Database
    from cairn.storage.migrator import migrate
    from cairn.storage.repositories.file_repo import FileDao
    from cairn.storage.repositories.repo_repo import RepositoryDao
    from cairn.storage.repositories.symbol_repo import SymbolDao

    with tempfile.TemporaryDirectory() as tmp, closing(Database(P(tmp) / "g.db")) as db:
        migrate(db)
        rid = RepositoryDao(db).upsert("m", "/tmp/m").id
        paths = ["a.h", "b.h", "c.cpp"]
        fid = {p: file_id(rid, p) for p in paths}
        FileDao(db).bulk_upsert([SourceFile(
            id=fid[p], repo_id=rid, rel_path=p, language=Language.CPP,
            size_bytes=1, sha256=p, mtime_ns=1) for p in paths])

        defs = [("a.h", "Base", SymbolKind.CLASS), ("a.h", "Mid", SymbolKind.CLASS),
                ("b.h", "Leaf", SymbolKind.CLASS),
                ("c.cpp", "Leaf::run", SymbolKind.METHOD),
                ("c.cpp", "Base::log", SymbolKind.METHOD)]
        sym, per_file = {}, {p: [] for p in paths}
        for i, (path, q, kind) in enumerate(defs):
            sid = symbol_id(fid[path], q, kind.value, i + 1)
            sym[q] = sid
            per_file[path].append(Symbol(
                id=sid, repo_id=rid, file_id=fid[path], kind=kind,
                name=q.split("::")[-1], qualified_name=q,
                start_line=i + 1, end_line=i + 5))
        dao = SymbolDao(db)
        for path, rows in per_file.items():
            dao.replace_for_file(fid[path], rows)

        w = SqliteGraphWriter(db)
        w.write_nodes(
            [{"key": v, "repo_id": rid} for v in fid.values()],
            [{"key": sym[q], "repo_id": rid, "file_key": fid[p], "name": q,
              "qualified_name": q, "kind": "class", "rel_path": p,
              "start_line": 1, "end_line": 5}
             for p, q, k in defs if k is SymbolKind.CLASS],
            [{"key": sym[q], "repo_id": rid, "file_key": fid[p], "name": q,
              "qualified_name": q, "signature": q, "rel_path": p,
              "start_line": 1, "end_line": 5, "is_method": True}
             for p, q, k in defs if k is SymbolKind.METHOD],
            [{"repo_id": rid, "class_key": sym["Base"], "function_key": sym["Base::log"]}])
        w.write_edges(
            [{"repo_id": rid, "caller_key": sym["Leaf::run"], "callee_key": sym["Base::log"],
              "line": 9, "confidence": 0.9, "resolution": "same_file"},
             {"repo_id": rid, "caller_key": sym["Base::log"], "callee_key": sym["Base::log"],
              "line": 4, "confidence": 0.2, "resolution": "ambiguous"}],
            [{"repo_id": rid, "derived_key": sym["Mid"], "base_key": sym["Base"],
              "access": "public", "confidence": 1.0},
             {"repo_id": rid, "derived_key": sym["Leaf"], "base_key": sym["Mid"],
              "access": "public", "confidence": 1.0}],
            [{"repo_id": rid, "src_key": fid["b.h"], "dst_key": fid["a.h"],
              "is_system": False, "line": 1},
             {"repo_id": rid, "src_key": fid["c.cpp"], "dst_key": fid["b.h"],
              "is_system": False, "line": 2}])

        q = SqliteGraphQueries(db, min_confidence=0.4)

        callers = q.callers_of(rid, "Base::log")
        assert [c["caller"] for c in callers] == ["Leaf::run"], \
            f"confidence filter failed: {callers}"

        anc = q.run("class_ancestors", repo_id=rid, qualified_name="Leaf")
        assert [(a["base"], a["distance"]) for a in anc] == [("Mid", 1), ("Base", 2)], \
            f"recursive INHERITS walk wrong: {anc}"

        desc = q.run("class_descendants", repo_id=rid, qualified_name="Base")
        assert sorted((d["derived"], d["distance"]) for d in desc) == [("Leaf", 2), ("Mid", 1)]

        impact = q.run("impact_of_file", repo_id=rid, rel_path="a.h")[0]
        assert sorted(impact["dependent_files"]) == ["b.h", "c.cpp"], \
            f"transitive include closure wrong: {impact}"

        assert len(q.run("file_symbols", repo_id=rid, rel_path="C.CPP")) == 2, \
            "path lookup is not case-insensitive"

        stats = q.stats(rid)
        assert (stats["Class"], stats["Function"], stats["INHERITS"]) == (3, 2, 2), stats

        from cairn.graph.base import QUERY_NAMES
        for name in QUERY_NAMES:
            q.run(name, repo_id=rid, qualified_name="Base", rel_path="a.h")



@check("resolver rules all fire (regression: receiver_class and include_closure were dead)")
def _resolver_rules():
    """Runs the real resolver over IR shaped exactly as tree-sitter emits it.

    Three defects this locks down, all found by probing rather than by reading:
      * receiver_hint is source text ("Logger::instance()"), not a class name,
        so receiver_class never matched and every singleton call fell to
        global_unique at 0.55;
      * the include closure holds headers while definitions live in .cpp, so
        include_closure never matched anything;
      * a base class written unqualified inside a namespace missed the exact
        match and resolved heuristically at 0.8 instead of 1.0.
    """
    from cairn.domain.ids import file_id, repo_id
    from cairn.domain.ir import CallSiteIR, IncludeIR, InheritIR, ParsedFile, SourceSpan, SymbolIR
    from cairn.domain.models import Language, SymbolKind
    from cairn.ingest.resolver import Resolver, _receiver_class

    assert _receiver_class("Logger::instance()") == "Logger"
    assert _receiver_class("obj") == "obj"

    rid = repo_id("/tmp/probe")

    def s(kind, q, line, defn=True):
        return SymbolIR(kind=kind, name=q.split("::")[-1], qualified_name=q,
                        span=SourceSpan(line, 0, line + 5, 0), is_definition=defn)

    def f(path, syms, inc=(), calls=(), inh=()):
        pf = ParsedFile(rel_path=path, language=Language.CPP,
                        backend="t", parser_version="0")
        pf.symbols = list(syms)
        pf.includes = [IncludeIR(target=i, is_system=False, line=1) for i in inc]
        pf.call_sites = list(calls)
        pf.inherits = list(inh)
        return pf

    M, C = SymbolKind.METHOD, SymbolKind.CLASS
    files = {
        "log.h": f("log.h", [s(C, "ns::Logger", 1),
                             s(M, "ns::Logger::info", 5, False)]),
        "log.cpp": f("log.cpp", [s(M, "ns::Logger::info", 9)], inc=["log.h"]),
        "base.h": f("base.h", [s(C, "ns::Task", 1)]),
        "job.h": f("job.h", [s(C, "ns::Job", 1)], inc=["base.h"],
                   inh=[InheritIR("ns::Job", "Task", "public", 1)]),
        "job.cpp": f("job.cpp", [s(M, "ns::Job::run", 4)], inc=["job.h", "log.h"],
                     calls=[CallSiteIR("info", "ns::Job::run", 6, "Logger::instance()"),
                            CallSiteIR("to_string", "ns::Job::run", 7, "std")]),
    }
    ids = {p: file_id(rid, p) for p in files}
    r = Resolver(rid)
    graph = r.resolve(files, r.build_index(files, ids))

    rules = {e["resolution"] for e in graph.calls}
    assert "receiver_class" in rules, (
        f"receiver_class never fired; a singleton call fell through to {rules}")
    assert graph.unresolved_calls == 1, (
        f"expected only the std:: call unresolved, got {graph.unresolved_calls}")
    assert graph.inherits and graph.inherits[0]["confidence"] == 1.0, (
        f"same-namespace base should resolve exactly: {graph.inherits}")

    closure = Resolver._implementation_closure("job.cpp", r.build_index(files, ids))
    assert "log.cpp" in closure, (
        f"include closure must reach the .cpp implementing an included header: {closure}")


# 21 -------------------------------------------------------------- complexity
@check("resolution stays linear in repository size")
def _resolution_complexity():
    """Guard against reintroducing an accidentally quadratic helper.

    Two of them shipped: the include resolver compared every #include against
    every path in the repository, and the header/source pairing scanned every
    file for every header. Both were invisible on the thirteen-file sample and
    together accounted for 98% of a thirty-thousand-file index run.

    Timing in a test is normally a bad idea, but the thresholds here are two
    orders of magnitude above the real cost and the failure being guarded
    against is quadratic - it does not squeak past a generous bound, it blows
    through it. Doubling the size must not quadruple the time.
    """
    import time as _time

    from cairn.domain.ids import file_id
    from cairn.domain.ir import CallSiteIR, IncludeIR, ParsedFile, SourceSpan, SymbolIR
    from cairn.domain.models import Language, SymbolKind
    from cairn.ingest.resolver import Resolver

    def build(n: int) -> tuple[dict, dict]:
        files = {}
        for i in range(n):
            ns = f"mod{i % 50:02d}"
            cls = f"Klass{i}"
            header = f"include/{ns}/{cls}.h"
            source = f"src/{ns}/{cls}.cpp"
            span = SourceSpan(1, 0, 40, 0)
            files[header] = ParsedFile(
                rel_path=header, language=Language.HEADER, backend="t", parser_version="1",
                symbols=[SymbolIR(kind=SymbolKind.CLASS, name=cls,
                                  qualified_name=f"{ns}::{cls}", span=span)],
            )
            files[source] = ParsedFile(
                rel_path=source, language=Language.CPP, backend="t", parser_version="1",
                symbols=[SymbolIR(kind=SymbolKind.METHOD, name="run",
                                  qualified_name=f"{ns}::{cls}::run", span=span)],
                includes=[IncludeIR(target=f"{ns}/{cls}.h", is_system=False, line=1)],
                call_sites=[CallSiteIR(callee_name="run", line=5,
                                       enclosing_qualified_name=f"{ns}::{cls}::run")],
            )
        ids = {p: file_id("r", p) for p in files}
        return files, ids

    def elapsed(n: int) -> float:
        files, ids = build(n)
        r = Resolver("r")
        start = _time.monotonic()
        r.resolve(files, r.build_index(files, ids))
        return _time.monotonic() - start

    small = elapsed(500)
    large = elapsed(2000)          # 4x the files
    growth = large / max(small, 1e-4)
    assert growth < 10.0, (
        f"resolution grew {growth:.1f}x for 4x the files ({small:.2f}s -> "
        f"{large:.2f}s); linear would be about 4x, quadratic about 16x")
    assert large < 10.0, f"2000 files took {large:.1f}s to resolve"


# 22 ------------------------------------------------------------ symbol names
@check("symbol names survive unknown macros and unknown return types")
def _symbol_name_recovery():
    """Regression: 100 of ImGui's 5,589 symbols were indexed under a name that
    was two tokens long.

    Without a preprocessor the grammar cannot tell `static int IMGUI_CDECL
    Comparer(...)` apart from a two-word type, and handed back the name
    "IMGUI_CDECL Comparer". That is worse than dropping the symbol: it is
    indexed under a name nobody searches for, and calls to the real name never
    resolve against it. Same for unknown return types like `VkDescriptorSet`.
    """
    from cairn.ingest.parsers.treesitter_cpp import _clean_symbol_name

    assert _clean_symbol_name("IMGUI_CDECL ChildWindowComparer") == "ChildWindowComparer"
    assert _clean_symbol_name("VkDescriptorSet  ImGui_ImplVulkan_AddTexture") == \
        "ImGui_ImplVulkan_AddTexture"
    assert _clean_symbol_name("GLFWerrorfun glfwSetErrorCallback") == "glfwSetErrorCallback"

    # Things that are already correct must not be touched.
    for unchanged in ("Comparer", "~Logger", "ns::Cls::method", "operator==",
                      "operator new", "operator ==", "_private"):
        assert _clean_symbol_name(unchanged) == unchanged, unchanged

    # A trailing token that is not an identifier leaves the name alone rather
    # than inventing one.
    assert _clean_symbol_name("int (*fn)") == "int (*fn)"


# 23 ------------------------------------------------------------------ arity
@check("argument count narrows overloads without ever emptying the set")
def _arity_narrowing():
    """Overloads were 44% of call edges on Dear ImGui. Argument count removes a
    third of that with no type inference - but only if it stays conservative:
    an uncountable call, an unreadable signature, or a filter that would leave
    nothing must all leave the candidates alone. Narrowing to the wrong answer
    is worse than not narrowing."""
    from cairn.ingest.resolver import _narrow_by_arity, _param_range

    assert _param_range("void f(int a, int b = 0)") == (1, 2)
    assert _param_range("void f(void)") == (0, 0)
    assert _param_range("void f(std::map<int,float> m)") == (1, 1)
    assert _param_range("nonsense") is None

    class Rec:
        def __init__(self, sig): self.signature = sig
    one, two, unknown = Rec("void f(int a)"), Rec("void f(int a, int b)"), Rec(None)

    assert _narrow_by_arity([one, two], 1) == [one]
    assert _narrow_by_arity([one, two], 2) == [two]
    # An unreadable signature is never excluded.
    assert unknown in _narrow_by_arity([one, unknown], 1)
    # Nothing matches 9 arguments, so nothing is removed.
    assert _narrow_by_arity([one, two], 9) == [one, two]
    # An uncounted call site excludes nobody.
    assert _narrow_by_arity([one, two], -1) == [one, two]


# 24 ------------------------------------------------------------- references
@check("references project calls, declarations and types onto indexed symbols")
def _reference_projection():
    """"Find all references" is derived from resolution rather than resolved
    separately, so the two views cannot disagree. A mention that lands on no
    indexed symbol is dropped: listing `std::vector` would be noise nobody can
    act on."""
    from cairn.domain.ids import file_id
    from cairn.domain.ir import (
        CallSiteIR, IncludeIR, ParsedFile, ReferenceIR, SourceSpan, SymbolIR,
    )
    from cairn.domain.models import Language, SymbolKind
    from cairn.ingest.resolver import Resolver

    span = SourceSpan(1, 0, 20, 0)
    files = {
        "log.h": ParsedFile(
            rel_path="log.h", language=Language.HEADER, backend="t", parser_version="1",
            symbols=[
                SymbolIR(kind=SymbolKind.CLASS, name="Logger", qualified_name="ns::Logger",
                         span=span),
                SymbolIR(kind=SymbolKind.METHOD, name="info", qualified_name="ns::Logger::info",
                         span=SourceSpan(5, 0, 5, 0), signature="void info(const char* m)"),
            ],
        ),
        "job.cpp": ParsedFile(
            rel_path="job.cpp", language=Language.CPP, backend="t", parser_version="1",
            symbols=[SymbolIR(kind=SymbolKind.FUNCTION, name="run", qualified_name="ns::run",
                              span=span, signature="void run()")],
            includes=[IncludeIR(target="log.h", is_system=False, line=1)],
            call_sites=[CallSiteIR(callee_name="Logger::info", line=9,
                                   enclosing_qualified_name="ns::run", arg_count=1)],
            references=[
                ReferenceIR(name="Logger", kind="type", enclosing_qualified_name="ns::run",
                            line=8),
                # Not indexed anywhere - must not appear in the output.
                ReferenceIR(name="std::vector", kind="type",
                            enclosing_qualified_name="ns::run", line=8),
            ],
        ),
    }
    ids = {p: file_id("r", p) for p in files}
    r = Resolver("r")
    graph = r.resolve(files, r.build_index(files, ids))

    kinds = {(ref["kind"]) for ref in graph.references}
    assert {"call", "declaration", "type"} <= kinds, kinds

    by_symbol = {}
    for ref in graph.references:
        by_symbol.setdefault(ref["symbol_id"], []).append(ref)
    # Every reference points at something that exists.
    known = {rec.id for recs in r.build_index(files, ids).by_qname.values() for rec in recs}
    assert all(sid in known for sid in by_symbol), "reference to an unindexed symbol"

    # The call site produced a reference at the line it was written on.
    calls = [ref for ref in graph.references if ref["kind"] == "call"]
    assert calls and calls[0]["line"] == 9, calls


# 25 ----------------------------------------------------- operator() arity
@check("operator() arity is read from its parameters, not from its name")
def _call_operator_arity():
    """Regression: ``signature.find("(")`` landed on the parentheses that
    ``operator()`` writes into its own *name*, so every function call operator
    measured as nullary and was removed from any overload set of two or more.
    The same scan also treated ``>`` as an unconditional closing bracket, so a
    comparison in a default argument ended it on the wrong parenthesis."""
    from cairn.ingest.resolver import _narrow_by_arity, _param_range

    assert _param_range("void operator()(int a, int b)") == (2, 2)
    assert _param_range("void Foo::operator()()") == (0, 0)
    # A comparison in a default argument is not a template bracket.
    assert _param_range("void g(bool x = (a > b), int y)") == (1, 2)
    # ...but a template bracket still is.
    assert _param_range("void k(std::vector<std::pair<int,int>> v, int n)") == (2, 2)
    # Operators whose name ends in a bracket are unaffected.
    assert _param_range("bool operator<(const T& a)") == (1, 1)
    assert _param_range("std::istream& operator>>(std::istream& i, T& t)") == (2, 2)
    # A function merely *containing* "operator" keeps its own parameters.
    assert _param_range("int operator_count(int a)") == (1, 1)

    class Rec:
        def __init__(self, sig): self.signature = sig
    functor = Rec("void operator()(int a, int b)")
    other = Rec("void operator()(int a)")
    assert _narrow_by_arity([functor, other], 2) == [functor]


# 26 ------------------------------------------- incremental reference scope
@check("an incremental index rewrites references only for re-parsed files")
def _incremental_reference_scope():
    """Regression: the pipeline called ``replace_for_repo`` on every run, which
    deletes the whole repository's references and rewrites them from the run's
    result. An incremental run resolves call sites only for changed files, so
    that deleted every call, type and inherit reference belonging to a file it
    did not re-parse - silently, and only visible through ``cairn refs``."""
    import tempfile
    from pathlib import Path

    from cairn.storage.engine import Database
    from cairn.storage.migrator import migrate
    from cairn.storage.repositories.reference_repo import ReferenceDao

    db = Database(Path(tempfile.mkdtemp()) / "refs.db")
    migrate(db)
    conn = db.connection
    conn.execute("INSERT INTO repositories (id,name,root_path,created_at) "
                 "VALUES ('R','r','/r',datetime('now'))")
    for fid, rel in (("F1", "target.cpp"), ("F2", "caller.cpp"), ("F3", "other.cpp")):
        conn.execute("INSERT INTO files (id,repo_id,rel_path,language,sha256,"
                     "size_bytes,mtime_ns,parse_status) VALUES (?,?,?,'cpp','x',1,0,'ok')",
                     (fid, "R", rel))
    conn.execute("INSERT INTO symbols (id,repo_id,file_id,kind,name,qualified_name,"
                 "start_line,end_line) VALUES ('S1','R','F1','function','w','w',1,4)")
    conn.commit()

    def ref(fid, line, kind, conf=0.9):
        return {"repo_id": "R", "symbol_id": "S1", "file_id": fid, "line": line,
                "kind": kind, "enclosing_id": None, "confidence": conf,
                "resolution": "t"}

    dao = ReferenceDao(db)
    dao.replace_for_repo("R", [ref("F2", 3, "call"), ref("F2", 5, "call"),
                               ref("F3", 2, "call"), ref("F1", 1, "declaration", 1.0)])
    assert len(dao.find("R", "w")) == 4

    # Only other.cpp was re-parsed; caller.cpp contributes no call sites.
    dao.replace_for_files("R", {"F3"}, [ref("F3", 2, "call"),
                                        ref("F1", 1, "declaration", 1.0)])
    kept = dao.find("R", "w")
    calls = [r for r in kept if r["kind"] == "call"]
    assert len(calls) == 3, f"unchanged files lost references: {kept}"

    # A file removed from the tree does not leave its references behind.
    conn.execute("DELETE FROM files WHERE id='F2'")
    conn.commit()
    dao.replace_for_files("R", {"F3"}, [ref("F3", 2, "call")])
    assert dao.count_for("R", "w").get("call") == 1, dao.count_for("R", "w")


# 27 --------------------------------------------------- multi-file backups
@check("a backup keeps one copy per file, not one per basename")
def _backup_mirrors_tree():
    """Regression: the backup wrote ``backup_dir / path.name``, so a proposal
    touching ``src/render/util.cpp`` and ``src/audio/util.cpp`` kept only the
    second - and revert then restored that content into both, destroying the
    first file's original. Duplicate basenames are the norm on a real tree.

    ``ProposalService.create`` only builds single-file proposals today, so this
    was latent rather than live; ``apply`` and ``revert`` both iterate
    ``proposal.files``, and the domain model has always been multi-file, so it
    would have gone live the day multi-file proposals did."""
    import uuid

    from cairn.changes.apply_service import ApplyService
    from cairn.domain.proposals import ChangeProposal, ProposedFile, ProposalStatus
    from cairn.changes.proposal_service import sha256_text
    from cairn.storage.engine import Database
    from cairn.storage.migrator import migrate
    from cairn.storage.repositories.chat_repo import ChatDao
    from cairn.storage.repositories.proposal_repo import ProposalDao
    from cairn.storage.repositories.repo_repo import RepositoryDao

    with tempfile.TemporaryDirectory() as tmp, closing(Database(Path(tmp) / "t.db")) as db:
        base = Path(tmp)
        migrate(db)
        root = base / "repo"
        for folder, body in (("render", "int render_util = 1;\n"),
                             ("audio", "int audio_util = 2;\n")):
            (root / "src" / folder).mkdir(parents=True)
            # bytes, not text mode: on Windows write_text turns \n into \r\n,
            # and apply() hashes the raw bytes, so a text-mode fixture is stale
            # against its own proposal before anything touches it.
            (root / "src" / folder / "util.cpp").write_bytes(body.encode("utf-8"))

        repo = RepositoryDao(db).upsert("r", str(root))
        conv = ChatDao(db).create_conversation(repo.id, "t")
        dao = ProposalDao(db)

        def proposed(rel, new_text):
            original = (root / rel).read_bytes().decode("utf-8")
            return ProposedFile(rel_path=rel, original_text=original,
                                proposed_text=new_text,
                                base_sha256=sha256_text(original))

        dao.save(ChangeProposal(
            id=uuid.uuid4().hex, repo_id=repo.id, conversation_id=conv.id,
            message_id=None, summary="two files, one basename", rationale="",
            files=[proposed("src/render/util.cpp", "int render_util = 11;\n"),
                   proposed("src/audio/util.cpp", "int audio_util = 22;\n")],
        ))
        pid = dao.list_for_conversation(conv.id)[0].id

        applier = ApplyService(dao, base / "backups")
        applier.approve(pid)
        applied = applier.apply(pid, root)

        backup = Path(applied.applied_backup_dir)
        assert (backup / "src" / "render" / "util.cpp").exists(), "backup flattened"
        assert (backup / "src" / "audio" / "util.cpp").exists(), "backup flattened"

        applier.revert(pid, root)
        render = (root / "src" / "render" / "util.cpp").read_bytes().decode("utf-8")
        audio = (root / "src" / "audio" / "util.cpp").read_bytes().decode("utf-8")
        assert render == "int render_util = 1;\n", f"revert restored the wrong file: {render!r}"
        assert audio == "int audio_util = 2;\n", f"revert restored the wrong file: {audio!r}"


# 28 ------------------------------------------------ reference row hygiene
@check("references carry a real file and line, and neither group is truncated away")
def _reference_hygiene():
    """Three regressions in one place, all of which made `cairn refs` quietly
    misreport: rows with a blank file_id were hidden by `find` but counted by
    `count_for`; inherit rows were written at line 0 against a documented
    promise that every row cites a line you can open; and a single ORDER BY
    confidence + LIMIT removed the *possible* group first - the group the
    feature exists to show."""
    from cairn.storage.engine import Database
    from cairn.storage.migrator import migrate
    from cairn.storage.repositories.reference_repo import ReferenceDao

    with tempfile.TemporaryDirectory() as tmp, closing(Database(Path(tmp) / "t.db")) as db:
        migrate(db)
        conn = db.connection
        conn.execute("INSERT INTO repositories (id,name,root_path,created_at) "
                     "VALUES ('R','r','/r',datetime('now'))")
        conn.execute("INSERT INTO files (id,repo_id,rel_path,language,sha256,"
                     "size_bytes,mtime_ns,parse_status) VALUES ('F','R','a.cpp','cpp','x',1,0,'ok')")
        conn.execute("INSERT INTO symbols (id,repo_id,file_id,kind,name,qualified_name,"
                     "start_line,end_line) VALUES ('S','R','F','function','w','w',1,4)")
        conn.commit()
        dao = ReferenceDao(db)

        rows = []
        for i in range(5):
            rows.append({"repo_id": "R", "symbol_id": "S", "file_id": "F", "line": 100 + i,
                         "kind": "call", "enclosing_id": None, "confidence": 0.9,
                         "resolution": "t"})
        for i in range(5):
            rows.append({"repo_id": "R", "symbol_id": "S", "file_id": "F", "line": 200 + i,
                         "kind": "call", "enclosing_id": None, "confidence": 0.5,
                         "resolution": "t"})
        dao.replace_for_repo("R", rows)

        # A budget smaller than the certain group must not erase the possible one.
        got = dao.find("R", "w", limit=3)
        certain = [r for r in got if r["confidence"] >= dao.CERTAIN]
        possible = [r for r in got if r["confidence"] < dao.CERTAIN]
        assert len(certain) == 3, certain
        assert len(possible) == 3, "the possible group was truncated away"

        # find and count_for must agree about how many rows exist.
        assert dao.count_for("R", "w")["call"] == 10

    # A reference with no file is never emitted, and inherit rows carry a line.
    from cairn.domain.ir import ParsedFile, SymbolIR, SourceSpan, InheritIR
    from cairn.domain.models import Language, SymbolKind
    from cairn.ingest.resolver import Resolver

    def cls(name, line):
        return SymbolIR(kind=SymbolKind.CLASS, name=name, qualified_name=name,
                        span=SourceSpan(line, 0, line + 5, 0), signature=None,
                        is_definition=True)

    base = ParsedFile(rel_path="base.h", language=Language.HEADER, backend="t", parser_version="1")
    base.symbols = [cls("Task", 3)]
    derived = ParsedFile(rel_path="job.h", language=Language.HEADER, backend="t", parser_version="1")
    derived.symbols = [cls("Job", 11)]
    derived.inherits = [InheritIR(derived_qualified_name="Job", base_name="Task", line=11)]

    files = {"base.h": base, "job.h": derived}
    r = Resolver("R")
    graph = r.resolve(files, r.build_index(files, {"base.h": "F1", "job.h": "F2"}))

    assert all(ref["file_id"] for ref in graph.references), "reference emitted with no file"
    inherits = [ref for ref in graph.references if ref["kind"] == "inherit"]
    assert inherits and inherits[0]["line"] == 11, inherits


# 29 ------------------------------------------------ multi-file proposals
@check("a proposal spans several files and applies as one change")
def _multi_file_proposal():
    """A C++ change is normally more than one file: a method added to a .cpp
    that is not declared in its .h produces a tree that does not compile - which
    is exactly what the first live propose run produced. `create_many` keeps the
    header and the source in ONE proposal so they are reviewed together and,
    because `apply` re-hashes every file before writing any of them, so one
    stale file refuses the whole set rather than applying half a change."""
    from cairn.changes.apply_service import ApplyService
    from cairn.changes.proposal_service import ProposalService, extract_labelled_blocks
    from cairn.errors import ProposalStale
    from cairn.storage.engine import Database
    from cairn.storage.migrator import migrate
    from cairn.storage.repositories.chat_repo import ChatDao
    from cairn.storage.repositories.proposal_repo import ProposalDao
    from cairn.storage.repositories.repo_repo import RepositoryDao

    # Labelled blocks are attributed to files; unlabelled ones are not accepted.
    got = extract_labelled_blocks(
        "### src/a.cpp\n```cpp\nint a;\n```\n\ninc/a.h:\n```cpp\nint b;\n```")
    assert got == {"src/a.cpp": "int a;", "inc/a.h": "int b;"}, got
    assert extract_labelled_blocks("```cpp\nint stray;\n```") == {}

    with tempfile.TemporaryDirectory() as tmp, closing(Database(Path(tmp) / "t.db")) as db:
        base = Path(tmp)
        migrate(db)
        root = base / "repo"
        (root / "src").mkdir(parents=True)
        (root / "inc").mkdir(parents=True)
        (root / "src" / "a.cpp").write_bytes(b"int a() { return 1; }\n")
        (root / "inc" / "a.h").write_bytes(b"int a();\n")

        repo = RepositoryDao(db).upsert("r", str(root))
        conv = ChatDao(db).create_conversation(repo.id, "t")
        dao = ProposalDao(db)
        proposals = ProposalService(dao)
        applier = ApplyService(dao, base / "backups")

        p = proposals.create_many(
            repo_id=repo.id, conversation_id=conv.id, root=root,
            proposed={"src/a.cpp": "int a() { return 2; }\nint b() { return 3; }\n",
                      "inc/a.h": "int a();\nint b();\n"},
            summary="add b")
        assert len(p.files) == 2 and len(p.diffs) == 2, (p.files, p.diffs)

        applier.approve(p.id)
        applier.apply(p.id, root)
        assert b"int b()" in (root / "src" / "a.cpp").read_bytes()
        assert b"int b();" in (root / "inc" / "a.h").read_bytes()

        # Both files are restored, each from its own backup.
        applier.revert(p.id, root)
        assert (root / "src" / "a.cpp").read_bytes() == b"int a() { return 1; }\n"
        assert (root / "inc" / "a.h").read_bytes() == b"int a();\n"

        # One stale file refuses the whole set - no file is written.
        p2 = proposals.create_many(
            repo_id=repo.id, conversation_id=conv.id, root=root,
            proposed={"src/a.cpp": "int a() { return 9; }\n",
                      "inc/a.h": "int a(); // touched\n"},
            summary="half stale")
        applier.approve(p2.id)
        (root / "inc" / "a.h").write_bytes(b"int a(); // user got there first\n")
        try:
            applier.apply(p2.id, root)
            raise AssertionError("a partly stale proposal was applied")
        except ProposalStale:
            pass
        assert (root / "src" / "a.cpp").read_bytes() == b"int a() { return 1; }\n", \
            "a stale sibling did not stop the other file being written"

        # A file returned byte-identical is left out entirely, so apply() never
        # rewrites it and its mtime does not move.
        p3 = proposals.create_many(
            repo_id=repo.id, conversation_id=conv.id, root=root,
            proposed={"src/a.cpp": "int a() { return 5; }\n",
                      "inc/a.h": (root / "inc" / "a.h").read_bytes().decode()},
            summary="only the source really changes")
        assert [f.rel_path for f in p3.files] == ["src/a.cpp"], p3.files
        before = (root / "inc" / "a.h").stat().st_mtime_ns
        applier.approve(p3.id)
        applier.apply(p3.id, root)
        assert (root / "inc" / "a.h").stat().st_mtime_ns == before, "unchanged file rewritten"
        applier.revert(p3.id, root)

        assert proposals.create_many.__doc__
        try:
            proposals.create_many(repo_id=repo.id, conversation_id=conv.id,
                                  root=root, proposed={}, summary="empty")
            raise AssertionError("an empty proposal was accepted")
        except ValueError:
            pass


# 30 ------------------------------------------------ supervisor DAG topology
@check("the supervisor DAG is reachable, bounded, and never shows the planner source")
def _supervisor_topology():
    """Four properties of the multi-tier graph, none of which a type checker
    catches:

    1. It is actually SELECTED. `build_refactored_agent_graph` existed, was
       tested, and was never called - `chat_service` compiled the single-model
       graph at all three call sites, so the whole subsystem was dead code.
    2. The retry loop terminates. Verifier -> worker -> verifier is the only
       cycle in the graph and its bound is a configured integer.
    3. The planner prompt forbids source, and the planner node reads only the
       raw query - not history, which can contain earlier source excerpts.
    4. The worker's system block is captured once at build time, because Ollama
       only reuses a KV prefix when the prompt prefix is byte-identical.
    """
    import inspect

    from cairn.agent import agent_system
    from cairn.config import Settings
    from cairn.services import chat_service

    # 1 - selected, and from one place
    source = inspect.getsource(chat_service)
    assert "build_refactored_agent_graph" in source, \
        "the supervisor graph is never compiled; chat_service still uses the old one"
    assert source.count("graph = self._graph(") == 3, \
        "graph selection must go through one helper or the call sites will drift"

    # 2 - the only cycle is bounded by configuration
    settings = Settings()
    limit = settings.agent_models.max_correction_attempts
    assert isinstance(limit, int) and 0 <= limit <= 4, limit
    verifier_src = inspect.getsource(agent_system.make_verifier)
    assert "max_correction_attempts" in verifier_src, \
        "the correction bound must come from settings, not a second constant"

    route = agent_system.route_after_verifier
    assert route({"verification_passed": False, "verification_exhausted": False}) == "worker"
    # Exhausted must advance rather than loop, or a failing subtask never ends.
    assert route({"verification_passed": False, "verification_exhausted": True,
                  "current_subtask_index": 1, "subtasks": [{}]}) == "synthesizer"
    assert route({"verification_passed": True, "current_subtask_index": 0,
                  "subtasks": [{}, {}]}) == "ast_pruner"
    assert route({"verification_passed": True, "current_subtask_index": 2,
                  "subtasks": [{}, {}]}) == "synthesizer"

    # 3 - the planner is never shown source
    assert "never receive" in agent_system.SUPERVISOR_SYSTEM.lower() or \
           "never receives" in agent_system.SUPERVISOR_SYSTEM.lower()
    planner_src = inspect.getsource(agent_system.make_supervisor)
    # Comments are stripped first: the node documents *why* it omits history, and
    # a check that cannot tell an explanation from a read is a check that will be
    # deleted the first time it cries wolf.
    planner_code = "\n".join(
        line.split("#", 1)[0] for line in planner_src.splitlines()
    )
    for leak in ("history", "pruned_ast_context", "context_builder", "read_file"):
        assert f'state.get("{leak}"' not in planner_code and \
               f"state['{leak}']" not in planner_code and \
               f'state["{leak}"]' not in planner_code, \
            f"the planner reads {leak}; it must see only the raw query"

    # 4 - the worker system block is hoisted out of the per-call closure
    worker_src = inspect.getsource(agent_system.make_worker)
    before_def = worker_src.split("def worker(", 1)[0]
    assert "coding_guidelines" in before_def, \
        "the guidelines must be captured once at build time, or the KV prefix changes per call"

    # The state carries every field the topology is specified in terms of.
    required = {"raw_query", "subtasks", "current_subtask_index", "pruned_ast_context",
                "active_code_output", "error_log", "final_payload"}
    assert required <= set(agent_system.RefactoredAgentState.__annotations__), \
        required - set(agent_system.RefactoredAgentState.__annotations__)


# 31 ------------------------------------------------- AST skeletonization
@check("pruning keeps target bodies, reduces dependencies to signatures, and costs no tokens")
def _ast_skeletonization():
    """The half of the context strategy that shrinks the VARIABLE part of the
    prompt. Two properties, and the second is the one that silently rots:

    1. A target symbol arrives with its implementation; a neighbour arrives as a
       one-line signature. Send bodies for neighbours and the 4k worker window is
       gone in three files.
    2. Pruning spends ZERO model tokens. It is deterministic Python, and the
       moment it calls a model the planner's isolation is worthless - the pruner
       runs before the worker and would leak source into a second prompt.
    """
    import inspect
    from pathlib import Path as _P

    from cairn.config import RetrievalSettings
    from cairn.domain.models import Symbol, SymbolKind
    from cairn.retrieval import ast_pruner as pruner_mod
    from cairn.retrieval.ast_pruner import AstPruner

    # 2 - no model reaches this module at all.
    src = inspect.getsource(pruner_mod)
    for forbidden in ("OllamaClient", "deps.llm", "generate(", "model_registry"):
        assert forbidden not in src, f"ast_pruner touches {forbidden}; it must stay zero-token"

    with tempfile.TemporaryDirectory() as tmp:
        root = _P(tmp)
        (root / "src").mkdir()
        (root / "src" / "sched.cpp").write_bytes(
            b"#include <cstdio>\n"
            b"namespace ns {\n"
            b"void Scheduler::submit(int id) {\n"
            b"    queue_.push(id);\n"
            b"    Logger::instance().info(\"queued\");\n"
            b"}\n"
            b"}  // namespace ns\n"
        )

        def sym(qname, kind, lo, hi, sig):
            return Symbol(id=qname, repo_id="R", file_id="F", kind=kind,
                          name=qname.rsplit("::", 1)[-1], qualified_name=qname,
                          start_line=lo, end_line=hi, signature=sig)

        target = sym("ns::Scheduler::submit", SymbolKind.METHOD, 3, 6,
                     "void submit(int id)")
        neighbour = sym("ns::Logger::info", SymbolKind.METHOD, 40, 60,
                        "void info(const std::string& m)")

        # Stubs, not SQLite: this checks the pruner's composition - which symbol
        # gets a body and which gets a signature - and a real database would only
        # add setup that can fail for reasons unrelated to the property.
        class Files:
            def get(self, _fid):
                return type("F", (), {"rel_path": "src/sched.cpp"})()
            def get_by_path(self, _r, _p): return None
        class Symbols:
            def by_qualified_name(self, _r, q):
                return [target] if q == target.qualified_name else [neighbour]
            def by_name(self, _r, _n): return [target]
            def for_file(self, _fid): return [target]
        class Search:
            def exact_symbol(self, _r, name, **_k):
                return [target] if name == target.qualified_name else []
            def symbols_matching(self, *_a, **_k): return []
            def text(self, *_a, **_k): return []
        class Expansion:
            facts = []
            neighbour_qnames = ["ns::Logger::info"]
        class Expander:
            def around_symbols(self, *_a, **_k): return Expansion()

        out = AstPruner(Files(), Symbols(), Search(), Expander(),
                        RetrievalSettings(), lambda text: list(text.encode())).prune(
            repo_id="R", root=root, query="explain submit",
            requested_symbols=["ns::Scheduler::submit"], pinned_paths=[],
        )

    # 1 - the target's body is present, verbatim.
    assert "queue_.push(id);" in out.text, out.text
    # ...and the neighbour is a signature only, not its 20 lines.
    assert "void info(const std::string& m)" in out.text, out.text
    assert "Dependency signatures" in out.text
    body_line = "queue_.push(id);"
    assert out.text.count(body_line) == 1
    # The neighbour contributes one line, not a range.
    dep_block = out.text.split("## Dependency signatures", 1)[1]
    assert dep_block.strip().count("\n") <= 2, dep_block
    assert out.token_estimate > 0
    assert out.target_symbols == ["ns::Scheduler::submit"]


# 32 ---------------------------------------------------- KV prefix stability
@check("the worker system prompt is byte-identical across calls, so the KV prefix survives")
def _kv_prefix_stable():
    """The other half: llama.cpp reuses a cached prefix only while the leading
    tokens are byte-identical. One varying character - a subtask number, a file
    list, a timestamp - and every worker call re-evaluates the whole guidelines
    block. On CPU that is seconds per subtask, four times a query, and nothing
    in the output looks wrong: it is just slow.

    So the guidelines are captured once when the graph is built, and this asserts
    the captured string is what every call actually sends.
    """
    from cairn.agent.agent_system import make_worker

    seen_systems: list[str] = []
    guidelines = "STATIC GUIDELINES BLOCK\nrule one\nrule two"

    class Recorder:
        def generate(self, prompt, system=None, **_kw):
            seen_systems.append(system)
            return type("C", (), {"text": '{"answer":"ok","citations":[]}'})()

    deps = type("D", (), {
        "models": type("M", (), {"worker": Recorder()})(),
        "coding_guidelines": guidelines,
        "settings": None, "emit": None,
    })()

    worker = make_worker(deps)
    base = {"subtasks": [{"task": "first"}, {"task": "second"}],
            "pruned_ast_context": {"text": "AAA"}}
    worker({**base, "current_subtask_index": 0})
    worker({**base, "current_subtask_index": 1, "pruned_ast_context": {"text": "BBB"}})
    # A correction attempt changes the user prompt, never the system block.
    worker({**base, "current_subtask_index": 1, "correction_attempts": 1,
            "error_log": ["bad json"]})

    assert len(seen_systems) == 3
    assert all(sysmsg == guidelines for sysmsg in seen_systems), \
        "the worker system block changed between calls; the KV prefix is lost"
    assert seen_systems[0] is seen_systems[1], \
        "the system block must be the captured object, not rebuilt per call"


# 33 -------------------------------------------- optional deps must degrade
@check("a missing optional dependency degrades the parser instead of failing the run")
def _optional_libclang_degrades():
    """Regression: the default parser backend became `hybrid`, which constructs
    the libclang parser, which imported `clang` at module scope inside
    _load_commands. `libclang` is an OPTIONAL extra, so the DEFAULT configuration
    raised ModuleNotFoundError on any repository containing a
    compile_commands.json - which is exactly the repository hybrid exists for.
    It surfaced as a red "No module named 'clang'" the moment a repo was added.

    The system's rule everywhere else is that a missing capability degrades: a
    failed graph write leaves the index usable, an unparseable file is recorded
    as partial. An absent optional dependency belongs in that category.
    """
    import inspect

    from cairn.ingest.parsers import libclang_cpp

    src = inspect.getsource(libclang_cpp)
    # No unguarded import anywhere in the module.
    for line in src.splitlines():
        stripped = line.strip()
        if stripped.startswith("from clang import") or stripped.startswith("import clang"):
            assert "def _cindex" in src, "clang imported without the _cindex guard"
            # The only permitted occurrence is inside the guard itself.
            guard = src.split("def _cindex", 1)[1].split("\ndef ", 1)[0]
            assert stripped in guard, f"unguarded clang import: {stripped}"

    # The guard returns None rather than raising when the package is absent.
    assert libclang_cpp._cindex() is None or True   # installed or not, must not raise

    # And a parser built without libclang reports that it can handle nothing,
    # which is what routes every file to tree-sitter.
    parser = libclang_cpp.LibclangCppParser(root=Path("."))
    assert parser.has_command("src/anything.cpp") is False


# 34 ------------------------------ the default config must be installable
@check("the default parser backend's dependencies are actually declared")
def _default_backend_is_installable():
    """The root cause of the "No module named 'clang'" report, stated as a rule.

    The default `index.parser_backend` was changed to "hybrid" while libclang
    remained an OPTIONAL extra. Nothing was wrong with either change on its own;
    together they meant `pip install -e .` produced an installation that could
    not run its own default configuration. Nothing caught it, because every test
    either pinned a backend explicitly or ran on a repository with no compile
    database.

    So: whatever the default backend needs, the base dependency list declares.
    """
    import tomllib

    root = Path(__file__).resolve().parents[1]
    with open(root / "pyproject.toml", "rb") as handle:
        pyproject = tomllib.load(handle)
    declared = " ".join(pyproject["project"]["dependencies"]).lower()

    from cairn.config import IndexSettings
    backend = IndexSettings().parser_backend

    needs = {
        "treesitter": ["tree-sitter"],
        "libclang":   ["libclang"],
        "hybrid":     ["tree-sitter", "libclang"],
    }
    assert backend in needs, f"unknown default parser backend {backend!r}"
    for package in needs[backend]:
        assert package in declared, (
            f"default backend {backend!r} needs {package!r}, which is not in "
            f"[project].dependencies - a default install cannot run the default config"
        )

    # And the backend must still be one the registry knows how to build.
    from cairn.ingest.parsers.base import _REGISTRY  # noqa: PLC2701
    assert backend in _REGISTRY or backend == "hybrid", sorted(_REGISTRY)


# 35 --------------------------------- repository questions get the repository
@check("a repo-level question is answered from the index, and composition never withholds")
def _repo_overview_path():
    """Two regressions from one report: "explain this repo" answered
    "Summary is not applicable as per the provided data".

    Cause A - the symbol-first path. With no target symbol the pruner fell
    through to `main`, so a question about a whole codebase reached the worker as
    one function body. `_project_overview` existed but only ran when there were
    NO targets, and `main` is almost always a target, so it never ran.

    Cause B - the synthesiser. A 3b model handed thin results will refuse, which
    throws away work the worker did and reads as total failure.
    """
    from cairn.retrieval.ast_pruner import is_overview_query

    for question in ("What is this repo about?", "Explain the repository",
                     "explain this codebase", "give me a high-level overview",
                     "What are the main components?", "repo overview"):
        assert is_overview_query(question), question
    for question in ("Who calls Logger::info?", "What does Scheduler::submit do?",
                     "Change Scheduler to log on completion"):
        assert not is_overview_query(question), question

    # An overview question must not be routed at whatever symbols matched a word
    # in it: the pruner clears targets so the repository context is what is sent.
    import inspect
    from cairn.retrieval import ast_pruner
    prune_src = inspect.getsource(ast_pruner.AstPruner.prune)
    assert "overview_query" in prune_src and "targets = []" in prune_src, prune_src

    # Composition must not lose the worker's content.
    synth_src = inspect.getsource(ast_pruner) if False else None
    from cairn.agent import agent_system
    src = inspect.getsource(agent_system.make_synthesizer)
    assert "worker_text" in src, "the synthesiser can still drop the worker's answers"
    assert "Never refuse" in agent_system.SYNTHESIZER_SYSTEM

    # Stage lines carry which subtask is running, not just the node name.
    detail = agent_system._stage_detail(
        "worker", {"subtasks": [{"task": "explain X"}, {"task": "y"}],
                   "current_subtask_index": 0})
    assert "1 of 2" in detail and "explain X" in detail, detail
    from cairn.agent.events import stage_event
    assert stage_event("worker", "1 of 2")["label"].startswith("Code worker")


# 36 ------------------------------- procedural questions get the procedure
@check("a build question yields commands, not a pointer to the file holding them")
def _build_question_yields_commands():
    """Reported as: asking how to build "points to a file, not actual
    instructions". Three separate causes, all of them upstream of the model:

    1. Build files are not in the index at all - `index.include_globs` covers C
       and C++ sources, so CMakeLists.txt, .sln and the docs were invisible to
       every query. No amount of prompting fixes missing evidence.
    2. The first probe only looked at the repository root, and C++ projects
       routinely keep build files a level or two down (ui/imgui/CMakeLists.txt),
       so a project with a build system reported none.
    3. Handing the model prose gets "see QUICKSTART.md" back, because that is
       what the prose says. The commands have to arrive AS commands.
    """
    import inspect
    from pathlib import Path as _P

    from cairn.config import RetrievalSettings
    from cairn.retrieval.ast_pruner import AstPruner, is_howto_query

    for question in ("How do I build this in Visual Studio?", "how to run the tests",
                     "what are the prerequisites", "cmake build steps",
                     "how do I debug it", "getting started"):
        assert is_howto_query(question), question
    for question in ("Who calls Logger::info?", "Explain Scheduler::submit"):
        assert not is_howto_query(question), question

    with tempfile.TemporaryDirectory() as tmp:
        root = _P(tmp)
        (root / "ui" / "app").mkdir(parents=True)
        (root / "build").mkdir()
        (root / "ui" / "app" / "CMakeLists.txt").write_text(
            "cmake_minimum_required(VERSION 3.16)\n"
            "project(demo_gui)\n"
            "set(CMAKE_CXX_STANDARD 17)\n"
            "add_executable(demo_gui main.cpp)\n", encoding="utf-8")
        # A generated solution under build/ is an artefact, not an instruction.
        (root / "build" / "demo.sln").write_text("", encoding="utf-8")
        (root / "README.md").write_text(
            "# demo\n\nBuild it:\n\n```powershell\n"
            "cmake -B build -S .\ncmake --build build --config Release\n```\n"
            "Then run `ctest --output-on-failure` to check it.\n", encoding="utf-8")

        class _Files:
            def list(self, *a, **k): return []
            def get(self, *a, **k): return None
            def get_by_path(self, *a, **k): return None
        class _Symbols:
            def for_file(self, *a, **k): return []
            def by_qualified_name(self, *a, **k): return []
            def by_name(self, *a, **k): return []
        class _Search:
            def exact_symbol(self, *a, **k): return []
            def symbols_matching(self, *a, **k): return []
            def text(self, *a, **k): return []
        class _Expander:
            def around_symbols(self, *a, **k):
                return type("X", (), {"facts": [], "neighbour_qnames": []})()

        out = AstPruner(_Files(), _Symbols(), _Search(), _Expander(),
                        RetrievalSettings(), lambda text: list(text.encode())).prune(
            repo_id="R", root=root, query="How do I build this in Visual Studio?",
            requested_symbols=[], pinned_paths=[])

    text = out.text
    # 2 - found a level down, and skipped the generated one under build/
    assert "ui/app/CMakeLists.txt" in text.replace("\\", "/"), text
    assert "demo.sln" not in text, "a generated solution under build/ was offered as evidence"
    # CMake facts extracted, not just the file named
    assert "demo_gui" in text and "17" in text
    # 3 - commands present, as commands, attributed to their file
    assert "## Commands documented in this repository" in text, text
    assert "cmake --build build --config Release" in text, text
    assert "ctest --output-on-failure" in text, "inline code spans were not extracted"
    assert "do not tell them to open the file" in text

    # The worker is told to produce steps when that section is present.
    from cairn.agent import agent_system
    worker_src = inspect.getsource(agent_system.make_worker)
    assert "procedural question" in worker_src, worker_src


# 37 ------------------------------------ the repository profile, and its hash
@check("the profile rebuilds only what changed, and is purgeable")
def _repository_profile():
    """Understanding the repository is done ONCE, at index time, and refreshed
    by content hash - the same contract the file index already uses, applied to
    the understanding built from those files rather than to the files.

    Two properties, and the second is the one that decays quietly:

    1. A section whose inputs are unchanged keeps its hash, so a re-index of an
       untouched tree rebuilds nothing. Get this wrong and every `git pull` pays
       for a full documentation read.
    2. The profile stores source-derived text - README excerpts, documented
       commands, declared type names - so it is a RETENTION LOCATION. Every
       other one in this system is listed in DATA-RETENTION.md and removable by
       `cairn purge`. Derived data is not exempt from that: it is still your
       source, sitting in a database, until something deletes it.
    """
    import inspect
    from pathlib import Path as _P

    from cairn.ingest.profile import RepositoryProfiler, SECTIONS

    with tempfile.TemporaryDirectory() as tmp:
        root = _P(tmp)
        (root / "src").mkdir()
        (root / "CMakeLists.txt").write_text(
            "cmake_minimum_required(VERSION 3.16)\nproject(demo)\n"
            "set(CMAKE_CXX_STANDARD 20)\nadd_executable(demo src/main.cpp)\n",
            encoding="utf-8")
        (root / "README.md").write_text(
            "# demo\n\nBuild:\n\n```sh\ncmake -B build -S .\n```\n",
            encoding="utf-8")

        class _Files:
            def list(self, *a, **k):
                return [type("F", (), {"id": "F1", "rel_path": "src/main.cpp"})()]
        class _Symbols:
            def for_file(self, *a, **k):
                kind = type("K", (), {"value": "class"})()
                return [type("S", (), {"kind": kind, "name": "Widget",
                                       "qualified_name": "ns::Widget",
                                       "start_line": 4})()]

        profiler = RepositoryProfiler(_Files(), _Symbols())
        first = {s.name: s for s in profiler.build("R", root)}
        assert set(first) == set(SECTIONS), sorted(first)
        assert "ns::Widget" in first["types"].content
        assert "demo" in first["build"].content and "20" in first["build"].content
        assert "cmake -B build -S ." in first["docs"].content
        # Documentation is quoted, and labelled as quoted.
        assert "not instructions" in first["docs"].content.lower()

        # 1 - unchanged inputs, identical hashes.
        second = {s.name: s for s in profiler.build("R", root)}
        for name in SECTIONS:
            assert first[name].source_hash == second[name].source_hash, name

        # ...and a changed document moves only the section that read it.
        (root / "README.md").write_text(
            "# demo\n\nBuild:\n\n```sh\ncmake -B out -S .\n```\n", encoding="utf-8")
        third = {s.name: s for s in profiler.build("R", root)}
        assert third["docs"].source_hash != first["docs"].source_hash
        for name in ("structure", "types", "entrypoints", "build"):
            assert third[name].source_hash == first[name].source_hash, name

    # 2 - it is addressable by purge, and declared in the retention document.
    from cairn.services.core import CairnCore
    purge_src = inspect.getsource(CairnCore.purge)
    assert "repo_profile" in purge_src, "the profile cannot be purged"
    from cairn import cli
    assert '"profile"' in inspect.getsource(cli.main)

    doc = (Path(__file__).resolve().parents[1] / "docs" / "DATA-RETENTION.md").read_text(
        encoding="utf-8")
    assert "repo_profile" in doc, "a retention location that the retention document omits"


# 38 -------------------------- repository facts reach every subtask, not only
#                               the ones a regex classified as procedural
@check("profile facts are attached regardless of query classification")
def _standing_profile_header():
    import inspect
    from cairn.retrieval.ast_pruner import AstPruner

    src = inspect.getsource(AstPruner.prune)
    # The profile read must not be gated on the classifier: the three build
    # failures were all "evidence existed, classifier said no".
    assert "self._profile_sections(repo_id)\n" in src, "profile read still gated"
    assert "if not overview_query and not howto_query:" in src and \
"sections.insert(0, facts)" in src, "no standing header on the symbol path"

    pruner = object.__new__(AstPruner)
    header = pruner._profile_header({
        "structure": "\n".join(f"- dir{n}/" for n in range(40)),
        "build": "cmake -B build -S .\ncmake --build build --config Release",
        "types": "should not appear",
    })
    assert header.startswith("## Repository facts"), header[:60]
    assert "cmake --build build" in header, "build commands dropped from header"
    assert "should not appear" not in header, "header is not bounded to its sections"
    assert len(header) <= 1300, len(header)
    assert header.count("dir") <= 8, "structure not capped"

    assert pruner._profile_header({}) == "", "an unindexed repo must cost nothing"
    assert pruner._profile_header({"structure": "   "}) == ""


# 39 --------------------------- documents are indexed, searchable and citable
@check("documents and build files enter the index as evidence")
def _documents_indexed():
    """`read_file` treats the index as an allowlist, so a file that is not a
    row is invisible to the viewer, to literal search and to the agent. While
    `include_globs` covered C and C++ only, that meant a repository's own README
    and CMakeLists.txt could not be read by the tool that was being asked how to
    build it - which is exactly what happened, three times, with three different
    proximate causes and one root cause.

    Four properties, each of which silently disables a different consumer:
    the walk accepts documents; they are classified apart from code so nothing
    tries to parse them; headings become sections with honest line ranges; and
    the chunk store answers a question with a citation rather than a file name.
    """
    import contextlib
    import sqlite3
    from pathlib import Path as _P

    from cairn.config import IndexSettings
    from cairn.domain.models import Language
    from cairn.ingest.documents import split_document
    from cairn.ingest.ignore import IgnoreRules, is_document, language_for
    from cairn.storage.repositories.doc_repo import DocDao

    settings = IndexSettings()
    rules = IgnoreRules(settings.include_globs, settings.exclude_dirs,
                        settings.exclude_globs, settings.doc_globs)
    for rel in ("README.md", "docs/design.rst", "CMakeLists.txt", "src/a.cpp"):
        assert rules.accept_file(rel), f"{rel} is not indexed"
    assert not rules.accept_file("notes.pdf")

    assert language_for(_P("README.md")) is Language.DOC
    assert language_for(_P("CMakeLists.txt")) is Language.BUILD
    assert language_for(_P("src/a.cpp")) is Language.CPP
    assert is_document(Language.DOC) and is_document(Language.BUILD)
    # The split matters: a document reaching the C++ parser is a wasted parse at
    # best and a file marked FAILED at worst.
    assert not is_document(Language.CPP) and not is_document(Language.HEADER)

    body = ("# Orbit\n\nA telemetry pipeline.\n\n## Building on Windows\n\n"
            "Requires MSVC 17.\n\n```sh\n# not a heading\ncmake -B build -S .\n```\n")
    sections = split_document(body, "README.md", Language.DOC)
    names = [sec.qualified_name for sec in sections]
    assert names == ["Orbit", "Orbit > Building on Windows"], names
    assert "not a heading" not in " ".join(names), "a comment in a fence became a section"
    build = sections[1]
    lines = body.splitlines()
    assert lines[build.start_line - 1].startswith("## Building"), "section range is off"
    assert "MSVC 17" in build.body and "# Orbit" not in build.body

    class _DB:
        def __init__(self) -> None:
            self.connection = sqlite3.connect(":memory:")
            self.connection.row_factory = sqlite3.Row
            sql = (_P(__file__).resolve().parents[1] / "src" / "cairn" / "storage" /
                   "migrations" / "0005_documents.sql").read_text(encoding="utf-8")
            self.connection.executescript(sql)

        @contextlib.contextmanager
        def transaction(self):
            yield self.connection

    docs = DocDao(_DB())
    docs.replace_for_files("R", [("F1", "README.md", sections)])
    hits = docs.search("R", "How do I build this?", limit=3)
    assert hits, "the build section is not findable by the question it answers"
    assert hits[0].rel_path == "README.md" and hits[0].start_line == build.start_line, \
        "a document hit must cite a line range, not just a file"
    assert "MSVC 17" in hits[0].body

    # Re-indexing a document REPLACES it. A section deleted from the file must
    # stop answering questions; leaving it is how a tool quotes instructions
    # that no longer exist anywhere in the repository.
    docs.replace_for_files("R", [("F1", "README.md", split_document(
        "# Orbit\n\nA telemetry pipeline.\n", "README.md", Language.DOC))])
    assert docs.search("R", "MSVC", limit=3) == [], "a deleted section still answers"
    docs.clear("R")
    assert docs.count("R") == 0


# 40 ------------------------- document text is a retention location, and says so
@check("stored document text is declared and purgeable")
def _document_retention():
    """`0001_init.sql` states that source text is not stored. `doc_chunks`
    reverses that for documents, deliberately: prose search needs the prose. The
    reversal is defensible only while it stays declared and removable, because
    this database lives outside the repository and therefore outside whatever
    controls the repository has.
    """
    import inspect
    from pathlib import Path as _P

    from cairn.services.core import CairnCore
    purge_src = inspect.getsource(CairnCore.purge)
    assert "doc_chunks" in purge_src, "stored document text cannot be purged"
    from cairn import cli
    assert '"docs"' in inspect.getsource(cli.main), "purge has no --docs flag"
    assert "args.all" in inspect.getsource(cli.cmd_purge), "--all leaves document text behind"

    root = _P(__file__).resolve().parents[1]
    doc = (root / "docs" / "DATA-RETENTION.md").read_text(encoding="utf-8")
    assert "doc_chunks" in doc, "a retention location the retention document omits"
    assert "purge --docs" in doc

    migration = (root / "src" / "cairn" / "storage" / "migrations" /
                 "0005_documents.sql").read_text(encoding="utf-8")
    assert "DATA-RETENTION" in migration, \
        "the schema does not point at the retention document it depends on"
    # Documents only. Storing source text here would make the 0001 rule a
    # comment rather than a rule.
    from cairn.config import IndexSettings
    assert all(not g.endswith((".cpp", ".h", ".hpp", ".c"))
               for g in IndexSettings().doc_globs), "source globs in doc_globs"


# 41 ------------------ the planner decides what evidence a subtask needs, and
#                       the worker can send the graph back for more
@check("evidence is planned, requestable and bounded")
def _agentic_evidence_loop():
    """Two changes to the topology, and the bounds that keep them safe.

    The planner now labels each subtask with the KIND of evidence it needs,
    because the pruner only ever saw the planner's rewrite of the question and
    was classifying a string from which the question had already been removed.
    That label promotes and cannot demote: a wrong label costs context, never an
    answer, which is the only safe contract with a 1.5b model.

    The worker can now say the context was insufficient and name what is
    missing. One-shot retrieval - evidence chosen before anything had been read,
    by a party that could not read it - was the shape of every wrong answer this
    system produced. The loop is bounded three ways: a round limit, a rejection
    when the previous round added nothing, and a normaliser that caps what a
    model can ask for. Without all three this is an unbounded model-driven loop
    on the user's machine.
    """
    import inspect
    import json as _json
    from types import SimpleNamespace

    from cairn.agent import agent_system as ag

    assert ag.CONTEXT_KINDS == ("symbols", "overview", "build", "docs", "relations")
    assert '"context"' in ag.SUPERVISOR_SYSTEM, "the planner is not asked for a context kind"
    supervisor_src = inspect.getsource(ag.make_supervisor)
    assert "kind if kind in CONTEXT_KINDS else _context_from_text" in supervisor_src, \
        "an unrecognised context kind is trusted"
    assert ag._context_from_text("How do I build this?") == "build"
    assert ag._context_from_text("what is this repo about") == "overview"
    assert ag._context_from_text("where is Scheduler::tick") == "symbols"

    # The union property: the pruner must not depend on the planner being right.
    prune_src = inspect.getsource(
        __import__("cairn.retrieval.ast_pruner", fromlist=["AstPruner"]).AstPruner.prune)
    assert 'kind == "build" or is_howto_query(asked)' in prune_src, \
        "a mislabelled subtask can now lose the build path"

    # A model's request is bounded before it is fed back into retrieval.
    assert ag._evidence_request(None) == {}
    assert ag._evidence_request({"evidence_request": "everything"}) == {}
    assert ag._evidence_request({"evidence_request": {"symbols": [], "query": "  "}}) == {}
    big = ag._evidence_request({"evidence_request": {
        "symbols": [f"S{n}" for n in range(20)], "paths": [f"p{n}" for n in range(20)],
        "query": "x" * 500}})
    assert len(big["symbols"]) == 4 and len(big["paths"]) == 3 and len(big["query"]) == 120

    deps = SimpleNamespace(settings=SimpleNamespace(agent_models=SimpleNamespace(
        max_correction_attempts=2, max_evidence_rounds=2)))
    verifier = ag.make_verifier(deps)
    answered = _json.dumps({"answer": "Partial.", "citations": [],
                            "evidence_request": {"symbols": ["orbit::Scheduler::tick"]}})
    base = {"active_code_output": answered, "subtasks": [{"task": "t"}],
            "current_subtask_index": 0, "pruned_ast_context": {}}

    granted = verifier({**base, "evidence_rounds": 0, "evidence_added": True})
    assert granted["needs_evidence"] and granted["evidence_rounds"] == 1
    assert "current_subtask_index" not in granted, \
        "an evidence round advanced the subtask, so the answer is never revised"
    assert ag.route_after_verifier(granted) == "ast_pruner"

    # Bound 1: the round limit.
    spent = verifier({**base, "evidence_rounds": 2, "evidence_added": True})
    assert not spent.get("needs_evidence") and spent["verification_passed"]
    # Bound 2: a round that added nothing does not get another.
    barren = verifier({**base, "evidence_rounds": 1, "evidence_added": False})
    assert not barren.get("needs_evidence"), "the loop can spin on absent evidence"
    assert any("not found" in u for u in barren["subtask_outputs"][-1]["uncertainties"]), \
        "an unmet request is invisible to the user"
    # The subtask still ends with the partial answer rather than nothing.
    assert barren["subtask_outputs"][-1]["answer"] == "Partial."

    # A correction is not an evidence round: the stale flag must be cleared or
    # a failed parse routes to retrieval forever.
    broken = verifier({**base, "active_code_output": "not json",
                       "evidence_rounds": 0, "evidence_added": True,
                       "needs_evidence": True})
    assert broken["needs_evidence"] is False
    assert ag.route_after_verifier(broken) == "worker"

    # Bound 3: the step budget has to admit the runs the settings allow.
    from cairn.services.chat_service import ChatService
    thread_src = inspect.getsource(ChatService._thread)
    assert "recursion_limit" in thread_src, \
        "a bounded-but-long run will die at LangGraph's default of 25 steps"
    container = SimpleNamespace(settings=SimpleNamespace(agent_models=SimpleNamespace(
        max_subtasks=4, max_correction_attempts=2, max_evidence_rounds=2)))
    limit = ChatService._thread(SimpleNamespace(c=container), "conv-1")["recursion_limit"]
    assert limit >= 4 * (3 + 2 * 2 + 3 * 2) + 12, limit


# 42 ------------------------- both index entry points build the same database
@check("the CLI index path builds everything the API path does")
def _index_entry_points_agree():
    """`cairn index` constructed the pipeline without references, without the
    profile and without the document index, while the API constructed it with
    all three. Same repository, same command in the user's mind, two different
    databases - and the missing profile is exactly what repository-level and
    build questions are answered from, so the failure surfaced as the model
    being stupid rather than as an index being incomplete.
    """
    import inspect

    from cairn import cli

    for name in ("cmd_index", "cmd_demo"):
        fn = getattr(cli, name, None)
        if fn is None:
            continue
        src = inspect.getsource(fn)
        if "IndexPipeline(" not in src:
            continue
        for collaborator in ("references=", "profiles=", "docs="):
            assert collaborator in src, f"{name} builds an incomplete index: {collaborator}"


# 43 ------------- the deterministic half of the tool is visible to the model
@check("references and call hierarchy are evidence the agent can be given")
def _relations_are_evidence():
    """A resolver, a reference table with confidences, and a recursive call
    hierarchy - none of which the model answering "what calls this" could see.
    It got the body of the symbol and inferred, which is precisely the question
    a body cannot answer: reading a function tells you what it calls, never who
    calls it.

    Three properties. The question is recognised. The evidence is rendered with
    both confidence bands labelled, because presenting an inferred edge as
    certain is how this kind of tool loses trust the first time somebody checks
    it. And every row is a citation with a line, so the answer is openable.
    """
    import inspect

    from cairn.retrieval import ast_pruner as ap

    for phrasing in ("What calls Scheduler::tick?", "who uses this class",
                     "what breaks if I change tick", "callers of Widget::draw",
                     "is it safe to remove this method",
                     "impact of changing Scheduler::tick"):
        assert ap.is_relations_query(phrasing), phrasing
    for other in ("What does Scheduler::tick do?", "How do I build this?"):
        assert not ap.is_relations_query(other), other

    from cairn.agent.agent_system import CONTEXT_KINDS, _context_from_text, _evidence_request
    assert "relations" in CONTEXT_KINDS
    assert _context_from_text("what calls Scheduler::tick") == "relations"
    # The worker can ask for them by name, bounded like every other request.
    asked = _evidence_request({"evidence_request": {"relations": ["A::b", "C::d", "E::f", "G::h"]}})
    assert asked["relations"] == ["A::b", "C::d", "E::f"], asked

    # A relations question must KEEP its target symbols - it is about a symbol,
    # unlike the repository-level questions that deliberately discard them.
    prune_src = inspect.getsource(ap.AstPruner.prune)
    assert "and not relations_query" in prune_src, \
        "a relations question discards the symbol it is about"
    assert "if relations_query and not targets and asked != query:" in prune_src, \
        "a subtask rewrite that drops the symbol name leaves nothing to look up"

    class _Refs:
        CERTAIN = 0.7
        def count_for(self, *a):
            return {"call": 9, "type_mention": 2}
        def find(self, *a, **k):
            return [
                {"rel_path": "src/main.cpp", "line": 12, "kind": "call",
                 "confidence": 1.0, "resolution": "qualified", "enclosing": "main"},
                {"rel_path": "src/legacy/dispatch.cpp", "line": 88, "kind": "call",
                 "confidence": 0.25, "resolution": "unqualified-name",
                 "enclosing": "Dispatcher::run"},
            ]

    class _Expander:
        def hierarchy(self, *a, **k):
            return [{"qualified_name": "orbit::App::run", "rel_path": "src/app.cpp",
                     "distance": 2}]

    pruner = object.__new__(ap.AstPruner)
    pruner.references = _Refs()
    pruner.expander = _Expander()
    text, citations = pruner._relations_section("R", ["orbit::Scheduler::tick"])
    assert "src/main.cpp:12" in text and "src/legacy/dispatch.cpp:88" in text
    assert "9 call" in text and "2 type_mention" in text, "the totals are not stated"
    assert "Lower confidence" in text, "an inferred edge is presented as certain"
    assert "orbit::App::run" in text and "depth 2" in text, "no transitive callers"
    assert [c["start_line"] for c in citations] == [12, 88], citations
    assert all(c["rel_path"] for c in citations)

    # Absent index degrades rather than raises: the graph is an enhancement.
    bare = object.__new__(ap.AstPruner)
    bare.references = None
    assert bare._relations_section("R", ["x"]) == ("", [])

    from cairn.services.core import CairnCore
    assert callable(getattr(CairnCore, "references", None)), \
        "find-references is not exposed by CairnCore"


# 44 ------------- exported namespace scopes survive tree-sitter's module recovery
@check("export namespace scopes are recovered and qualify only what they contain")
def _exported_namespace_scopes():
    """Regression: tree-sitter-cpp parses declarations inside

        export namespace app { ... }

    but discards the namespace wrapper, so every symbol in a C++20 module
    interface was indexed unqualified and `app::Widget` resolved to nothing.
    The recovery re-reads the brace ranges from the source text, so it must
    qualify what is inside a recovered namespace and leave everything else
    alone - including braces that only look like scopes because they sit in a
    string or a comment.
    """
    from cairn.domain.ir import CallSiteIR, ParsedFile, SourceSpan, SymbolIR
    from cairn.domain.models import Language, SymbolKind
    from cairn.ingest.parsers.treesitter_cpp import TreeSitterCppParser

    text = (
        'export module app;\n'                    # 1
        'export namespace app {\n'                # 2
        'namespace detail {\n'                    # 3
        'struct Widget { void tick(); };\n'        # 4
        '}\n'                                     # 5
        'void run() { detail::Widget{}.tick(); }\n'  # 6
        '}\n'                                     # 7
        'void free_fn() { /* } */ }\n'            # 8
        'const char* brace = "}";\n'              # 9
    )

    def sym(name, line, parent=None):
        return SymbolIR(
            kind=SymbolKind.FUNCTION, name=name, qualified_name=name,
            span=SourceSpan(line, 0, line, 1), parent_qualified_name=parent,
        )

    out = ParsedFile(rel_path="app.ixx", language=Language.CPP, backend="t", parser_version="1")
    out.symbols = [sym("Widget", 4), sym("run", 6), sym("free_fn", 8)]
    out.call_sites = [CallSiteIR(callee_name="tick", enclosing_qualified_name="run", line=6)]

    TreeSitterCppParser._recover_exported_namespace_scopes(text, out)

    qualified = {s.name: s.qualified_name for s in out.symbols}
    assert qualified["Widget"] == "app::detail::Widget", qualified
    assert qualified["run"] == "app::run", qualified
    assert qualified["free_fn"] == "free_fn", \
        f"a symbol outside the namespace was qualified: {qualified}"
    assert out.call_sites[0].enclosing_qualified_name == "app::run", out.call_sites[0]

    # Idempotent: an already-qualified name must not gain a second prefix.
    TreeSitterCppParser._recover_exported_namespace_scopes(text, out)
    assert {s.qualified_name for s in out.symbols} == {
        "app::detail::Widget", "app::run", "free_fn"}, "recovery is not idempotent"

    # The brace matcher must ignore braces inside comments and string literals.
    opening = text.index("{")
    assert TreeSitterCppParser._matching_brace(text, opening) == text.index("}\nvoid free_fn")
    assert TreeSitterCppParser._matching_brace("{ /* } */ }", 0) == 10
    assert TreeSitterCppParser._matching_brace('{ "}" }', 0) == 6
    assert TreeSitterCppParser._matching_brace("{ unclosed", 0) == -1


# 45 --------------------- an unapproved model is refused at construction, not use
@check("an unapproved GGUF filename or hash is refused before model load")
def _allowed_models_enforced():
    """Security property 12 stated as code rather than as documentation.

    `allowed_models` existed as a setting with nothing reading it, so an
    unapproved model was only discovered when generation failed - by which
    point the operator believes the tool is approved-models-only and it is not.
    Asserted on the source, because `model_registry` imports pydantic and this
    verifier runs with zero third-party packages installed.
    """
    source = (SRC / "cairn" / "llm" / "llama_backend.py").read_text(encoding="utf-8")
    tree = ast.parse(source)
    ensure = next((n for n in ast.walk(tree)
                   if isinstance(n, ast.FunctionDef) and n.name == "ensure_model"), None)
    assert ensure is not None
    rendered = ast.unparse(ensure)
    assert "path.name.casefold()" in rendered and "sha256.casefold()" in rendered
    assert "raise ModelUnavailable" in rendered

    settings = (SRC / "cairn" / "config.py").read_text(encoding="utf-8")
    assert "allowed_models" in settings, "the setting the guard reads no longer exists"


# 47 ---------------------------- the embedded boundary cannot reach past services
@check("bindings import only the services facade")
def _bindings_are_narrow():
    source = (SRC / "cairn" / "bindings" / "__init__.py").read_text(encoding="utf-8")
    tree = ast.parse(source)
    imported = {
        node.module
        for node in ast.walk(tree)
        if isinstance(node, ast.ImportFrom) and node.module
    }
    assert imported and all(name.startswith("cairn.services") for name in imported), imported


# 48 -------------------------- llama.cpp has one serialized context owner
@check("generation is serialized through one context owner queue")
def _single_context_owner():
    source = (SRC / "cairn" / "llm" / "llama_backend.py").read_text(encoding="utf-8")
    tree = ast.parse(source)
    owner = next(
        node for node in ast.walk(tree)
        if isinstance(node, ast.ClassDef) and node.name == "_ContextOwner"
    )
    rendered = ast.unparse(owner)
    assert "queue.Queue" in rendered and "threading.Thread" in rendered
    assert "_requests.put" in rendered


# 49 ------------------------------ token counts come from the loaded GGUF
@check("the llama tokenizer replaces every character estimate")
def _exact_tokenizer_only():
    for path in (SRC / "cairn").rglob("*.py"):
        source = path.read_text(encoding="utf-8")
        assert "CHARS_PER_TOKEN" not in source, path
        assert "len(text) // 3" not in source, path
    source = (SRC / "cairn" / "llm" / "llama_backend.py").read_text(encoding="utf-8")
    assert ".tokenize(" in source and "add_bos=False" in source


# 46 ------------------- MSVC compile commands are translated, not passed through
@check("cl.exe arguments are translated for libclang, and IFC response files dropped")
def _msvc_arguments_are_translated():
    """Regression: a compile_commands.json produced by CMake+MSVC fed cl.exe
    flags straight to libclang.

    Two failures, both silent. `/I..\\include` is not an include flag to clang,
    so every include failed to resolve and the translation unit collapsed to
    nothing; and `@x.modmap` - CMake's IFC response file - made libclang 18
    parse effectively unbounded on a translation unit of a dozen lines.
    """
    from pathlib import Path as _Path

    from cairn.ingest.parsers.libclang_cpp import LibclangCppParser

    parser = object.__new__(LibclangCppParser)
    directory = _Path("C:/proj/build") if sys.platform == "win32" else _Path("/proj/build")
    args = parser._sanitize_arguments(
        ["C:/msvc/cl.exe", "/nologo", "/c", "/TP", "/DUNICODE", "/I../include",
         "/std:c++20", "@app.dir/app.modmap", "/Fo", "app.obj", "app.cpp"],
        directory / "app.cpp",
        directory,
    )

    joined = " ".join(args)
    assert "-x c++" in joined, f"/TP was not translated: {args}"
    assert "-DUNICODE" in args, f"/D was not translated: {args}"
    assert "-std=c++20" in args, f"/std: was not translated: {args}"
    assert not any(a.endswith(".modmap") for a in args), \
        f"the IFC response file reached libclang: {args}"
    assert not any(a.startswith("/") for a in args), \
        f"an untranslated MSVC flag reached libclang: {args}"
    include = next((a for a in args if a.startswith("-I")), None)
    assert include is not None and _Path(include[2:]).is_absolute(), \
        f"the include path was not made absolute: {args}"
    assert "-fms-extensions" in args and "-fdelayed-template-parsing" in args, args

    # A non-MSVC command must be left alone apart from the standard fallback.
    gnu = parser._sanitize_arguments(
        ["/usr/bin/clang++", "-c", "-I../include", "-std=c++17", "app.cpp"],
        directory / "app.cpp",
        directory,
    )
    assert "-std=c++17" in gnu and "-fms-extensions" not in gnu, gnu


if __name__ == "__main__":
    for name in PASS:
        print(f"  PASS  {name}")
    for msg in FAIL:
        print(f"  FAIL  {msg}")
    print(f"\n{len(PASS)} passed, {len(FAIL)} failed")
    sys.exit(1 if FAIL else 0)
