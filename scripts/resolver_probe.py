"""Run the REAL resolver against IR that mirrors what tree-sitter emits for
minisched. The resolver consumes ParsedFile IR, not source, so this exercises
the actual production code path without tree-sitter installed.

The IR below reproduces what redsquirrel/ingest/parsers/treesitter_cpp.py would produce
for the real files - in particular that `Logger::instance().info(msg)` yields
callee_name="info" with receiver_hint="Logger::instance()", because tree-sitter
sees a field_expression whose argument is itself a call expression.
"""
import sys; sys.path.insert(0, "src")
from redsquirrel.domain.ids import file_id, repo_id
from redsquirrel.domain.ir import CallSiteIR, IncludeIR, InheritIR, ParsedFile, SourceSpan, SymbolIR
from redsquirrel.domain.models import Language, SymbolKind
from redsquirrel.ingest.resolver import CONFIDENCE, Resolver

RID = repo_id("/tmp/minisched")
C, S, M, F = SymbolKind.CLASS, SymbolKind.STRUCT, SymbolKind.FUNCTION, SymbolKind.FUNCTION

def sym(kind, qname, line, defn=True):
    return SymbolIR(kind=kind, name=qname.split("::")[-1], qualified_name=qname,
                    span=SourceSpan(line, 0, line + 6, 0), signature=qname,
                    is_definition=defn)

pf = {}
def add(path, symbols, includes=(), calls=(), inherits=()):
    p = ParsedFile(rel_path=path, language=Language.CPP, backend="test", parser_version="0")
    p.symbols = list(symbols)
    p.includes = [IncludeIR(target=t, is_system=False, line=3) for t in includes]
    p.call_sites = list(calls)
    p.inherits = list(inherits)
    pf[path] = p

def call(callee, inside, line, hint=None):
    return CallSiteIR(callee_name=callee, enclosing_qualified_name=inside,
                      line=line, receiver_hint=hint)

MTH = SymbolKind.METHOD

# --- headers: declarations only (is_definition=False) --------------------
add("include/minisched/logger.h",
    [sym(C, "minisched::Logger", 8),
     sym(MTH, "minisched::Logger::instance", 12, False),
     sym(MTH, "minisched::Logger::info", 18, False),
     sym(MTH, "minisched::Logger::warn", 19, False),
     sym(MTH, "minisched::Logger::error", 20, False),
     sym(MTH, "minisched::Logger::debug", 17, False),
     sym(MTH, "minisched::Logger::write", 24, False)])

add("include/minisched/task.h",
    [sym(C, "minisched::Task", 10), sym(C, "minisched::TimedTask", 32),
     sym(MTH, "minisched::Task::execute", 16, False),
     sym(MTH, "minisched::Task::name", 18, False),
     sym(MTH, "minisched::TimedTask::execute", 38, False),
     sym(MTH, "minisched::TimedTask::runOnce", 44, False)],
    inherits=[InheritIR("minisched::TimedTask", "Task", "public", 32)])

add("include/minisched/queue.h",
    [sym(C, "minisched::TaskQueue", 9),
     sym(MTH, "minisched::TaskQueue::push", 13, False),
     sym(MTH, "minisched::TaskQueue::pop", 14, False)],
    includes=["minisched/task.h"])

add("include/minisched/scheduler.h",
    [sym(C, "minisched::Scheduler", 16), sym(S, "minisched::SchedulerStats", 10),
     sym(MTH, "minisched::Scheduler::run", 22, False),
     sym(MTH, "minisched::Scheduler::stop", 23, False),
     sym(F, "minisched::makeDefaultScheduler", 40, False)],
    includes=["minisched/queue.h", "minisched/task.h"])

add("include/minisched/tasks/print_task.h",
    [sym(C, "minisched::PrintTask", 9),
     sym(MTH, "minisched::PrintTask::execute", 15, False)],
    includes=["minisched/task.h"],
    inherits=[InheritIR("minisched::PrintTask", "Task", "public", 9)])

add("include/minisched/tasks/retry_task.h",
    [sym(C, "minisched::RetryTask", 10),
     sym(MTH, "minisched::RetryTask::runOnce", 20, False),
     sym(MTH, "minisched::RetryTask::backoffDelayMs", 24, False)],
    includes=["minisched/task.h"],
    inherits=[InheritIR("minisched::RetryTask", "TimedTask", "public", 10)])

# --- sources: definitions + the real call sites ---------------------------
add("src/logger.cpp",
    [sym(MTH, "minisched::Logger::instance", 9),
     sym(MTH, "minisched::Logger::write", 32),
     sym(MTH, "minisched::Logger::debug", 40),
     sym(MTH, "minisched::Logger::info", 44),
     sym(MTH, "minisched::Logger::warn", 48),
     sym(MTH, "minisched::Logger::error", 52),
     sym(MTH, "minisched::Logger::levelName", 20)],
    includes=["minisched/logger.h"],
    calls=[call("write", "minisched::Logger::debug", 41),
           call("write", "minisched::Logger::info", 45),
           call("write", "minisched::Logger::warn", 49),
           call("write", "minisched::Logger::error", 53),
           call("levelName", "minisched::Logger::write", 35)])

add("src/task.cpp",
    [sym(MTH, "minisched::Task::name", 20), sym(MTH, "minisched::TimedTask::execute", 44)],
    includes=["minisched/task.h", "minisched/logger.h"],
    calls=[call("runOnce", "minisched::TimedTask::execute", 47),
           # Logger::instance().debug(...) -> field_expression on a call expression
           call("instance", "minisched::TimedTask::execute", 55, None),
           call("debug", "minisched::TimedTask::execute", 55, "Logger::instance()"),
           call("to_string", "minisched::TimedTask::execute", 56, "std"),
           call("name", "minisched::TimedTask::execute", 55)])

add("src/queue.cpp",
    [sym(MTH, "minisched::TaskQueue::push", 12), sym(MTH, "minisched::TaskQueue::pop", 25),
     sym(MTH, "minisched::TaskQueue::isFull", 8)],
    includes=["minisched/queue.h", "minisched/logger.h"],
    calls=[call("isFull", "minisched::TaskQueue::push", 19),
           call("instance", "minisched::TaskQueue::push", 20),
           call("warn", "minisched::TaskQueue::push", 20, "Logger::instance()"),
           call("name", "minisched::TaskQueue::push", 20, "task"),
           call("push_back", "minisched::TaskQueue::push", 23, "items_"),
           call("move", "minisched::TaskQueue::push", 23, "std")])

add("src/scheduler.cpp",
    [sym(MTH, "minisched::Scheduler::run", 48), sym(MTH, "minisched::Scheduler::stop", 24),
     sym(MTH, "minisched::Scheduler::submit", 12),
     sym(MTH, "minisched::Scheduler::recordOutcome", 33),
     sym(MTH, "minisched::Scheduler::reportProgress", 41),
     sym(F, "minisched::makeDefaultScheduler", 72)],
    includes=["minisched/scheduler.h", "minisched/logger.h"],
    calls=[call("instance", "minisched::Scheduler::run", 50),
           call("info", "minisched::Scheduler::run", 50, "Logger::instance()"),
           call("pop", "minisched::Scheduler::run", 53, "queue_"),
           call("execute", "minisched::Scheduler::run", 58, "task"),
           call("recordOutcome", "minisched::Scheduler::run", 59),
           call("reportProgress", "minisched::Scheduler::run", 60),
           call("stop", "minisched::Scheduler::run", 62),
           call("instance", "minisched::Scheduler::stop", 30),
           call("info", "minisched::Scheduler::stop", 30, "Logger::instance()"),
           call("instance", "minisched::Scheduler::reportProgress", 45),
           call("debug", "minisched::Scheduler::reportProgress", 45, "Logger::instance()"),
           call("push", "minisched::Scheduler::submit", 14, "queue_"),
           call("instance", "minisched::makeDefaultScheduler", 73),
           call("setLevel", "minisched::makeDefaultScheduler", 73, "Logger::instance()")])

add("src/tasks/print_task.cpp",
    [sym(MTH, "minisched::PrintTask::execute", 16)],
    includes=["minisched/tasks/print_task.h", "minisched/logger.h"],
    calls=[call("instance", "minisched::PrintTask::execute", 19),
           call("error", "minisched::PrintTask::execute", 19, "Logger::instance()"),
           call("instance", "minisched::PrintTask::execute", 24),
           call("info", "minisched::PrintTask::execute", 24, "Logger::instance()"),
           call("name", "minisched::PrintTask::execute", 19),
           call("setStatus", "minisched::PrintTask::execute", 25)])

add("src/tasks/retry_task.cpp",
    [sym(MTH, "minisched::RetryTask::runOnce", 32),
     sym(MTH, "minisched::RetryTask::backoffDelayMs", 22)],
    includes=["minisched/tasks/retry_task.h", "minisched/logger.h"],
    calls=[call("instance", "minisched::RetryTask::runOnce", 35),
           call("error", "minisched::RetryTask::runOnce", 35, "Logger::instance()"),
           call("instance", "minisched::RetryTask::runOnce", 40),
           call("info", "minisched::RetryTask::runOnce", 40, "Logger::instance()"),
           call("backoffDelayMs", "minisched::RetryTask::runOnce", 45),
           call("instance", "minisched::RetryTask::runOnce", 46),
           call("warn", "minisched::RetryTask::runOnce", 46, "Logger::instance()"),
           call("to_string", "minisched::RetryTask::runOnce", 46, "std")])

add("src/main.cpp", [sym(F, "main", 20)],
    includes=["minisched/scheduler.h", "minisched/logger.h",
              "minisched/tasks/print_task.h", "minisched/tasks/retry_task.h"],
    calls=[call("makeDefaultScheduler", "main", 23),
           call("submit", "main", 25, "scheduler"),
           call("run", "main", 36, "scheduler")])

fids = {p: file_id(RID, p) for p in pf}
r = Resolver(RID)
idx = r.build_index(pf, fids)
g = r.resolve(pf, idx)

by_id = {}
for p, parsed in pf.items():
    for s in parsed.symbols:
        from redsquirrel.domain.ids import symbol_id
        by_id[symbol_id(fids[p], s.qualified_name, s.kind.value, s.span.start_line)] = s.qualified_name

print(f"nodes: {len(g.files)} files, {len(g.classes)} classes, {len(g.functions)} functions")
print(f"edges: {len(g.calls)} CALLS, {len(g.inherits)} INHERITS, {len(g.includes)} INCLUDES")
print(f"unresolved calls: {g.unresolved_calls}\n")

print("--- who calls Logger::info / warn / error / debug? ---")
log_methods = {"minisched::Logger::info", "minisched::Logger::warn",
               "minisched::Logger::error", "minisched::Logger::debug"}
hits = [(by_id.get(e["caller_key"]), by_id.get(e["callee_key"]), e["confidence"], e["resolution"])
        for e in g.calls if by_id.get(e["callee_key"]) in log_methods]
for caller, callee, conf, rule in sorted(hits):
    print(f"  {conf:.2f}  {rule:<16} {caller}  ->  {callee.split('::')[-1]}")
print(f"  ({len(hits)} edges)\n")

print("--- resolution rule distribution ---")
from collections import Counter
for rule, n in Counter(e["resolution"] for e in g.calls).most_common():
    print(f"  {n:>3}  {rule}  (confidence {CONFIDENCE[rule]})")

print("\n--- inheritance ---")
for e in g.inherits:
    print(f"  {by_id.get(e['derived_key'])} -> {by_id.get(e['base_key'])}  conf={e['confidence']}")
