"""SQLite graph backend, exercised against a hand-built minisched graph.

Needs no external services, which is the point: the entire graph layer is now
testable in CI without a database server.
"""

from __future__ import annotations

import pytest

from redsquirrel.domain.ids import file_id, symbol_id
from redsquirrel.domain.models import Language, SourceFile, Symbol, SymbolKind
from redsquirrel.graph.sqlite_backend import SqliteGraphQueries, SqliteGraphWriter
from redsquirrel.storage.repositories.file_repo import FileDao
from redsquirrel.storage.repositories.repo_repo import RepositoryDao
from redsquirrel.storage.repositories.symbol_repo import SymbolDao

PATHS = ["include/minisched/logger.h", "src/logger.cpp",
         "include/minisched/task.h", "src/task.cpp",
         "include/minisched/queue.h", "src/queue.cpp",
         "include/minisched/scheduler.h", "src/scheduler.cpp",
         "include/minisched/tasks/print_task.h", "src/tasks/print_task.cpp",
         "include/minisched/tasks/retry_task.h", "src/tasks/retry_task.cpp",
         "src/main.cpp"]

CLASSES = [("include/minisched/logger.h", "minisched::Logger", 8),
           ("include/minisched/task.h", "minisched::Task", 10),
           ("include/minisched/task.h", "minisched::TimedTask", 30),
           ("include/minisched/queue.h", "minisched::TaskQueue", 9),
           ("include/minisched/scheduler.h", "minisched::Scheduler", 16),
           ("include/minisched/tasks/print_task.h", "minisched::PrintTask", 9),
           ("include/minisched/tasks/retry_task.h", "minisched::RetryTask", 10)]

METHODS = [("src/logger.cpp", "minisched::Logger::instance", 9),
           ("src/logger.cpp", "minisched::Logger::info", 44),
           ("src/logger.cpp", "minisched::Logger::warn", 48),
           ("src/logger.cpp", "minisched::Logger::write", 32),
           ("src/task.cpp", "minisched::TimedTask::execute", 44),
           ("src/queue.cpp", "minisched::TaskQueue::push", 12),
           ("src/queue.cpp", "minisched::TaskQueue::pop", 25),
           ("src/scheduler.cpp", "minisched::Scheduler::run", 48),
           ("src/scheduler.cpp", "minisched::Scheduler::stop", 24),
           ("src/scheduler.cpp", "minisched::makeDefaultScheduler", 72),
           ("src/tasks/print_task.cpp", "minisched::PrintTask::execute", 16),
           ("src/tasks/retry_task.cpp", "minisched::RetryTask::runOnce", 32),
           ("src/tasks/retry_task.cpp", "minisched::RetryTask::backoffDelayMs", 22)]


@pytest.fixture()
def graph(db):
    """Build the minisched graph in SQLite and return (repo_id, queries)."""
    repo = RepositoryDao(db).upsert("minisched", "/tmp/minisched")
    rid = repo.id
    fid = {p: file_id(rid, p) for p in PATHS}
    FileDao(db).bulk_upsert([
        SourceFile(id=fid[p], repo_id=rid, rel_path=p, language=Language.CPP,
                   size_bytes=1, sha256=p, mtime_ns=1) for p in PATHS])

    sym, per_file = {}, {p: [] for p in PATHS}
    for path, qname, line in CLASSES + METHODS:
        kind = SymbolKind.CLASS if (path, qname, line) in CLASSES else SymbolKind.METHOD
        sid = symbol_id(fid[path], qname, kind.value, line)
        sym[qname] = sid
        per_file[path].append(Symbol(
            id=sid, repo_id=rid, file_id=fid[path], kind=kind,
            name=qname.split("::")[-1], qualified_name=qname,
            start_line=line, end_line=line + 8, signature=qname))
    dao = SymbolDao(db)
    for path, rows in per_file.items():
        if rows:
            dao.replace_for_file(fid[path], rows)

    writer = SqliteGraphWriter(db)
    classes = [{"key": sym[q], "repo_id": rid, "file_key": fid[p], "name": q.split("::")[-1],
                "qualified_name": q, "kind": "class", "rel_path": p,
                "start_line": ln, "end_line": ln + 8} for p, q, ln in CLASSES]
    functions = [{"key": sym[q], "repo_id": rid, "file_key": fid[p], "name": q.split("::")[-1],
                  "qualified_name": q, "signature": q, "rel_path": p,
                  "start_line": ln, "end_line": ln + 8, "is_method": True}
                 for p, q, ln in METHODS]
    links = [{"repo_id": rid, "class_key": sym[q.rsplit("::", 1)[0]], "function_key": sym[q]}
             for _, q, _ in METHODS if q.rsplit("::", 1)[0] in sym]
    writer.write_nodes([{"key": v, "repo_id": rid} for v in fid.values()],
                       classes, functions, links)

    def c(s, d, line, conf=0.9, rule="same_file"):
        return {"repo_id": rid, "caller_key": sym[s], "callee_key": sym[d],
                "line": line, "confidence": conf, "resolution": rule}

    writer.write_edges(
        [c("minisched::Scheduler::run", "minisched::Logger::info", 50),
         c("minisched::Scheduler::stop", "minisched::Logger::info", 30),
         c("minisched::PrintTask::execute", "minisched::Logger::info", 24),
         c("minisched::RetryTask::runOnce", "minisched::Logger::info", 40),
         c("minisched::TimedTask::execute", "minisched::Logger::info", 55, 0.25, "ambiguous"),
         c("minisched::Scheduler::run", "minisched::TaskQueue::pop", 53),
         c("minisched::RetryTask::runOnce", "minisched::RetryTask::backoffDelayMs", 45),
         c("minisched::Scheduler::run", "minisched::Scheduler::stop", 62),
         c("minisched::TaskQueue::push", "minisched::Logger::warn", 20)],
        [{"repo_id": rid, "derived_key": sym[d], "base_key": sym[b],
          "access": "public", "confidence": 1.0}
         for d, b in [("minisched::TimedTask", "minisched::Task"),
                      ("minisched::PrintTask", "minisched::Task"),
                      ("minisched::RetryTask", "minisched::TimedTask")]],
        [{"repo_id": rid, "src_key": fid[s], "dst_key": fid[d],
          "is_system": False, "line": 3}
         for s, d in [("include/minisched/scheduler.h", "include/minisched/queue.h"),
                      ("include/minisched/queue.h", "include/minisched/task.h"),
                      ("src/scheduler.cpp", "include/minisched/scheduler.h"),
                      ("src/main.cpp", "include/minisched/scheduler.h"),
                      ("include/minisched/tasks/retry_task.h", "include/minisched/task.h"),
                      ("src/tasks/retry_task.cpp",
                       "include/minisched/tasks/retry_task.h")]])
    return rid, SqliteGraphQueries(db, min_confidence=0.4)


def _short(qname: str) -> str:
    parts = qname.split("::")
    return "::".join(parts[-2:]) if len(parts) > 2 else parts[-1]


def test_callers_of_filters_low_confidence(graph):
    """The 0.25 'ambiguous' edge must be excluded at the 0.4 threshold."""
    rid, q = graph
    got = sorted(_short(r["caller"]) for r in q.callers_of(rid, "minisched::Logger::info"))
    assert got == ["PrintTask::execute", "RetryTask::runOnce",
                   "Scheduler::run", "Scheduler::stop"]


def test_low_threshold_admits_the_ambiguous_edge(db, graph):
    rid, _ = graph
    lenient = SqliteGraphQueries(db, min_confidence=0.1)
    assert len(lenient.callers_of(rid, "minisched::Logger::info")) == 5


def test_class_ancestors_walks_two_levels(graph):
    """RetryTask -> TimedTask -> Task. This is the recursive CTE standing in
    for a variable-length INHERITS traversal."""
    rid, q = graph
    rows = q.run("class_ancestors", repo_id=rid, qualified_name="minisched::RetryTask")
    assert [(r["base"].split("::")[-1], r["distance"]) for r in rows] == [
        ("TimedTask", 1), ("Task", 2)]


def test_class_descendants_walks_the_other_way(graph):
    rid, q = graph
    rows = q.run("class_descendants", repo_id=rid, qualified_name="minisched::Task")
    assert sorted((r["derived"].split("::")[-1], r["distance"]) for r in rows) == [
        ("PrintTask", 1), ("RetryTask", 2), ("TimedTask", 1)]


def test_class_methods(graph):
    rid, q = graph
    rows = q.run("class_methods", repo_id=rid, qualified_name="minisched::Logger")
    assert sorted(r["method"].split("::")[-1] for r in rows) == [
        "info", "instance", "warn", "write"]


def test_callees_of(graph):
    rid, q = graph
    rows = q.callees_of(rid, "minisched::Scheduler::run")
    assert sorted(r["callee"].split("::")[-1] for r in rows) == ["info", "pop", "stop"]


def test_include_edges_both_directions(graph):
    rid, q = graph
    out = q.run("includes_of", repo_id=rid, rel_path="include/minisched/scheduler.h")
    assert [r["rel_path"] for r in out] == ["include/minisched/queue.h"]
    inc = q.run("included_by", repo_id=rid, rel_path="include/minisched/scheduler.h")
    assert sorted(r["rel_path"] for r in inc) == ["src/main.cpp", "src/scheduler.cpp"]


def test_impact_of_file_is_transitive(graph):
    """Changing task.h reaches files that include it only indirectly."""
    rid, q = graph
    rows = q.run("impact_of_file", repo_id=rid, rel_path="include/minisched/task.h")
    assert sorted(rows[0]["dependent_files"]) == [
        "include/minisched/queue.h", "include/minisched/scheduler.h",
        "include/minisched/tasks/retry_task.h", "src/main.cpp",
        "src/scheduler.cpp", "src/tasks/retry_task.cpp"]


def test_path_lookup_is_case_insensitive(graph):
    rid, q = graph
    assert len(q.run("file_symbols", repo_id=rid, rel_path="SRC/LOGGER.CPP")) == 4


def test_neighbourhood_reports_direction(graph):
    rid, q = graph
    rows = q.neighbourhood(rid, "minisched::Logger::info")
    assert sorted({(r["relation"], r["outgoing"]) for r in rows}) == [
        ("CALLS", 0), ("CONTAINS", 0)]


def test_stats(graph):
    rid, q = graph
    s = q.stats(rid)
    assert (s["File"], s["Class"], s["Function"]) == (13, 7, 13)
    assert (s["CALLS"], s["INHERITS"], s["INCLUDES"]) == (9, 3, 6)


def test_drop_repository_clears_edges(db, graph):
    rid, q = graph
    SqliteGraphWriter(db).drop_repository(rid)
    assert q.callers_of(rid, "minisched::Logger::info") == []
