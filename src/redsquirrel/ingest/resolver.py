"""Turns unresolved parser IR into scored graph edges.

This module exists because a single-file parser cannot know what a name refers
to. Rather than pretending, every edge it produces carries a ``confidence`` and
a ``resolution`` label naming the rule that produced it. Retrieval filters on
confidence; the UI can label inferred edges as inferred.

Call resolution ladder, highest confidence first:

  same_file        0.90  unique definition of that name in the same file
  receiver_class   0.85  ``obj.foo()`` where obj's written type owns a ``foo``
  method_of_scope  0.80  unqualified call inside a class that has that method
  include_closure  0.70  unique definition among files this file includes
  global_unique    0.55  exactly one definition of that name in the repository
  ambiguous        0.25  several candidates; the top few are all emitted
  (no match)       drop  almost always a system or third-party call

The numbers are deliberately coarse. They are a ranking signal for retrieval,
not a probability, and tuning them against a real repository is step 14.
"""

from __future__ import annotations

from collections import defaultdict
from dataclasses import dataclass, field
from typing import Any

from redsquirrel.domain.ids import FileId, RepoId, SymbolId, normalise_path, symbol_id
from redsquirrel.domain.ir import ParsedFile
from redsquirrel.domain.models import SymbolKind
from redsquirrel.logging import get_logger

log = get_logger(__name__)

AMBIGUOUS_FANOUT = 3

CONFIDENCE = {
    "clang": 1.0,
    "qualified_name": 0.95,
    "same_file": 0.90,
    "receiver_type": 0.88,
    "receiver_class": 0.85,
    "method_of_scope": 0.80,
    "namespace_scope": 0.78,
    "include_closure": 0.70,
    "global_unique": 0.55,
    "ambiguous": 0.25,
}

#: How far up an inheritance chain to look for an inherited method. Deep enough
#: for real hierarchies, shallow enough that a cycle in malformed code cannot
#: hang the indexer.
MAX_BASE_WALK = 6


@dataclass(slots=True)
class SymbolRecord:
    id: SymbolId
    file_id: FileId
    rel_path: str
    kind: SymbolKind
    name: str
    qualified_name: str
    start_line: int
    end_line: int
    signature: str | None
    is_definition: bool


#: Signature parameter ranges are parsed once per distinct signature. On a large
#: codebase the same overload set is consulted thousands of times.
_PARAM_RANGE_CACHE: dict[str, tuple[int, int] | None] = {}

_UNBOUNDED = 1 << 20

_PARAM_RANGE_CACHE_MAX = 200_000
"""Cleared wholesale rather than evicted one at a time: this is a pure function
of its key, so a cold cache costs re-parsing and never a wrong answer."""


def _params_open(signature: str) -> int:
    """Index of the ``(`` that opens the parameter list.

    ``operator()`` writes a pair of parentheses into the *name*, so the first
    ``(`` in ``void Foo::operator()(int a, int b)`` opens the operator's name
    and not its parameters. Reading it as the parameter list makes every
    function call operator look nullary, which then removes the correct
    candidate from an overload set.
    """
    search_from = 0
    at = signature.find("operator")
    if at != -1:
        after = at + len("operator")
        while after < len(signature) and signature[after].isspace():
            after += 1
        if signature.startswith("()", after):
            search_from = after + 2
    return signature.find("(", search_from)


def _param_range(signature: str | None) -> tuple[int, int] | None:
    """How many arguments a declaration accepts, as (minimum, maximum).

    Returns None when the signature cannot be read, which must be treated as
    "accepts anything" rather than "accepts nothing" - guessing here would drop
    real edges.

    Defaults widen the range (``f(int a, int b = 0)`` accepts 1 or 2) and ``...``
    removes the upper bound. Commas inside templates, nested parentheses or
    braced initialisers are not separators.

    ``<`` and ``>`` are counted separately from the bracket depth and only when
    the ``<`` directly follows an identifier, because in a default argument they
    are far more likely to be comparisons than template brackets: treating the
    ``>`` in ``f(bool x = (a > b), int y)`` as a closing bracket ends the scan
    on the wrong parenthesis and undercounts the parameters.
    """
    if signature is None:
        return None
    cached = _PARAM_RANGE_CACHE.get(signature)
    if cached is not None or signature in _PARAM_RANGE_CACHE:
        return cached

    result: tuple[int, int] | None = None
    open_at = _params_open(signature)
    if open_at != -1:
        depth = 0
        angle = 0
        params: list[str] = []
        current: list[str] = []
        closed = False
        previous = ""
        for ch in signature[open_at:]:
            if ch == "<":
                if previous.isalnum() or previous == "_":
                    angle += 1
            elif ch == ">":
                if angle:
                    angle -= 1
            elif ch in "([{":
                depth += 1
                previous = ch
                if depth == 1:
                    continue
            elif ch in ")]}":
                depth -= 1
                if depth == 0:
                    closed = True
                    break
            previous = ch
            if depth == 1 and angle == 0 and ch == ",":
                params.append("".join(current))
                current = []
                continue
            current.append(ch)
        if closed:
            tail = "".join(current).strip()
            if tail:
                params.append(tail)
            cleaned = [p.strip() for p in params if p.strip()]
            if len(cleaned) == 1 and cleaned[0] == "void":
                cleaned = []
            variadic = any(p == "..." for p in cleaned)
            cleaned = [p for p in cleaned if p != "..."]
            required = sum(1 for p in cleaned if "=" not in p)
            result = (required, _UNBOUNDED if variadic else len(cleaned))

    # Bounded: a long-lived `redsquirrel serve` indexes many repositories, and an
    # unbounded module-global would keep every signature any of them ever had.
    if len(_PARAM_RANGE_CACHE) >= _PARAM_RANGE_CACHE_MAX:
        _PARAM_RANGE_CACHE.clear()
    _PARAM_RANGE_CACHE[signature] = result
    return result


def _narrow_by_arity(
    candidates: list[SymbolRecord], arg_count: int
) -> list[SymbolRecord]:
    """Drop overloads that cannot accept this many arguments.

    Overloads are the single largest source of ambiguity on real C++, and this
    separates most of them without any type inference. It is deliberately
    conservative: a call whose arguments could not be counted, a signature that
    could not be read, or a filter that would remove every candidate all leave
    the set untouched. Narrowing to the wrong answer is worse than not
    narrowing.
    """
    if arg_count < 0 or len(candidates) < 2:
        return candidates
    kept = []
    for candidate in candidates:
        span = _param_range(candidate.signature)
        if span is None or span[0] <= arg_count <= span[1]:
            kept.append(candidate)
    return kept or candidates


@dataclass(slots=True)
class ResolvedGraph:
    """Row dicts shaped exactly for the graph writer's statements."""

    files: list[dict[str, Any]] = field(default_factory=list)
    classes: list[dict[str, Any]] = field(default_factory=list)
    functions: list[dict[str, Any]] = field(default_factory=list)
    method_links: list[dict[str, Any]] = field(default_factory=list)
    calls: list[dict[str, Any]] = field(default_factory=list)
    inherits: list[dict[str, Any]] = field(default_factory=list)
    includes: list[dict[str, Any]] = field(default_factory=list)
    references: list[dict[str, Any]] = field(default_factory=list)
    unresolved_calls: int = 0


def _receiver_class(hint: str) -> str:
    """Reduce a written receiver expression to a candidate class name.

    tree-sitter hands back the literal source text before the ``.`` or ``->``,
    which for the extremely common singleton idiom is ``Logger::instance()``,
    not ``Logger``. Looking that up as a class name never matched, so the
    highest-confidence rule below (receiver_class, 0.85) was dead code and every
    such call fell through to global_unique at 0.55.

    Strip the call parentheses and any qualification, and the idiom resolves.
    A plain variable (``queue_``, ``task``) still fails to match a class name
    and correctly falls through to the weaker rules.
    """
    text = hint.strip()
    if "(" in text:
        text = text.split("(", 1)[0]
    text = text.rstrip(" \t*&")
    if "::" in text:
        text = text.rsplit("::", 1)[0] if text.endswith(")") else text.rsplit("::", 1)[0]
    return text.strip()


class SymbolIndex:
    """Repository-wide name lookup built once per index run."""

    def __init__(self) -> None:
        self.by_qname: dict[str, list[SymbolRecord]] = defaultdict(list)
        self.by_name: dict[str, list[SymbolRecord]] = defaultdict(list)
        self.by_file: dict[str, list[SymbolRecord]] = defaultdict(list)
        self.classes_by_name: dict[str, list[SymbolRecord]] = defaultdict(list)
        self.file_ids: dict[str, FileId] = {}
        self.norm_paths: dict[str, str] = {}
        """normalised path -> real stored path, built lazily for include matching."""
        self.paths_by_basename: dict[str, list[tuple[str, str]]] = defaultdict(list)
        """basename -> [(normalised path, real path)]. See _resolve_include."""
        self.includes: dict[str, set[str]] = defaultdict(set)

        self.classes_by_qname: dict[str, SymbolRecord] = {}
        self.methods_by_class: dict[str, dict[str, list[SymbolRecord]]] = defaultdict(
            lambda: defaultdict(list))
        self.member_types: dict[str, dict[str, str]] = defaultdict(dict)
        """class qualified name -> member variable -> written type."""
        self.local_types: dict[str, dict[str, str]] = defaultdict(dict)
        """function qualified name -> local variable -> written type."""
        self.bases: dict[str, list[str]] = defaultdict(list)
        """class qualified name -> base class qualified names."""
        self.sources_by_stem: dict[str, list[str]] = defaultdict(list)
        """file stem -> non-header paths. Built once; see _implementation_closure."""
        self.closure_cache: dict[str, set[str]] = {}
        self._callable_cache: dict[str, list[SymbolRecord]] = {}

    def index_files(self) -> None:
        """Group source files by stem, once.

        Pairing ``foo.h`` with ``foo.cpp`` used to be done by scanning every
        file in the repository, inside a loop over every header, inside a loop
        over every file. On thirty thousand files that is a few billion string
        comparisons and it dominated the entire index run - parsing all thirty
        thousand files takes about five seconds by comparison.
        """
        for path in self.by_file:
            tail = path.rsplit("/", 1)[-1]
            if tail.endswith((".h", ".hpp", ".hh", ".hxx", ".inl")):
                continue
            self.sources_by_stem[tail.rsplit(".", 1)[0]].append(path)

    def add(self, record: SymbolRecord) -> None:
        self.by_qname[record.qualified_name].append(record)
        self.by_name[record.name].append(record)
        self.by_file[record.rel_path].append(record)
        if record.kind in (SymbolKind.CLASS, SymbolKind.STRUCT):
            self.classes_by_name[record.name].append(record)
            self.classes_by_qname.setdefault(record.qualified_name, record)
        elif record.kind in (SymbolKind.FUNCTION, SymbolKind.METHOD):
            if "::" in record.qualified_name:
                owner = record.qualified_name.rsplit("::", 1)[0]
                self.methods_by_class[owner][record.name].append(record)

    # -- type lookup ------------------------------------------------------
    def class_for_type(self, type_name: str, enclosing_scope: str | None) -> str | None:
        """Turn a written type into the qualified name of a class we indexed.

        Tries the name as written, then qualified by each enclosing scope of the
        caller (so a member declared ``Peer* p;`` inside ``ns::Owner`` finds
        ``ns::Peer``), then a unique bare-name match. Returns None rather than
        guessing when several classes share the name - a wrong class produces a
        wrong edge at high confidence, which is worse than no edge.
        """
        if not type_name:
            return None
        if type_name in self.classes_by_qname:
            return type_name
        if enclosing_scope:
            parts = enclosing_scope.split("::")
            for cut in range(len(parts), 0, -1):
                candidate = "::".join(parts[:cut]) + "::" + type_name
                if candidate in self.classes_by_qname:
                    return candidate
        bare = type_name.rsplit("::", 1)[-1]
        matches = self.classes_by_name.get(bare, [])
        if len(matches) == 1:
            return matches[0].qualified_name
        return None

    def method_on(self, class_qname: str, method: str) -> list[SymbolRecord]:
        """The method on this class, or the nearest base that declares it."""
        seen: set[str] = set()
        frontier = [class_qname]
        for _ in range(MAX_BASE_WALK):
            nxt: list[str] = []
            for cls in frontier:
                if cls in seen:
                    continue
                seen.add(cls)
                found = self.methods_by_class.get(cls, {}).get(method, [])
                if found:
                    return self.definitions(found)
                nxt.extend(self.bases.get(cls, ()))
            if not nxt:
                break
            frontier = nxt
        return []

    def definitions(self, candidates: list[SymbolRecord]) -> list[SymbolRecord]:
        """Prefer definitions over declarations; fall back if only prototypes."""
        defs = [c for c in candidates if c.is_definition]
        return defs or candidates

    def functions_named(self, name: str) -> list[SymbolRecord]:
        """Every function or method with this name, definitions preferred.

        Memoised, and that is not a micro-optimisation. On a large codebase the
        popular names are extremely popular: ``update`` might have four thousand
        definitions, and rebuilding and re-filtering that list once per call site
        is quadratic in the number of classes. Sixty of the eighty-four seconds
        of an eight-thousand-file index run were spent here.
        """
        cached = self._callable_cache.get(name)
        if cached is None:
            cached = self.definitions([
                r for r in self.by_name.get(name, [])
                if r.kind in (SymbolKind.FUNCTION, SymbolKind.METHOD)
            ])
            self._callable_cache[name] = cached
        return cached


class Resolver:
    def __init__(self, repo_id: RepoId) -> None:
        self.repo_id = repo_id

    # ------------------------------------------------------------------ build
    def build_index(self, parsed: dict[str, ParsedFile], file_ids: dict[str, FileId]) -> SymbolIndex:
        index = SymbolIndex()
        index.file_ids = dict(file_ids)
        for rel_path, pf in parsed.items():
            fid = file_ids[rel_path]
            for sym in pf.symbols:
                index.add(
                    SymbolRecord(
                        id=symbol_id(fid, sym.qualified_name, sym.kind.value, sym.span.start_line),
                        file_id=fid,
                        rel_path=rel_path,
                        kind=sym.kind,
                        name=sym.name,
                        qualified_name=sym.qualified_name,
                        start_line=sym.span.start_line,
                        end_line=sym.span.end_line,
                        signature=sym.signature,
                        is_definition=sym.is_definition,
                    )
                )
            for var in pf.variables:
                if not var.scope_qualified_name:
                    continue
                table = index.member_types if var.is_member else index.local_types
                # First declaration wins: a later shadowing local is rarer than
                # a re-declaration in a header we also parsed.
                table[var.scope_qualified_name].setdefault(var.name, var.type_name)
            for inc in pf.includes:
                target = self._resolve_include(inc.target, index)
                if target:
                    index.includes[rel_path].add(target)

        index.index_files()

        # Base classes, resolved by name, so that an inherited method can be
        # found from the derived class. Done after every symbol is known.
        for pf in parsed.values():
            for rel in pf.inherits:
                derived = rel.derived_qualified_name
                base_written = rel.base_name.split("<")[0].strip()
                base_qname = index.class_for_type(base_written, derived)
                if base_qname and base_qname != derived:
                    index.bases[derived].append(base_qname)
        return index

    @staticmethod
    def _resolve_include(target: str, index: "SymbolIndex") -> str | None:
        """Match ``#include "core/foo.h"`` to an indexed path by suffix.

        No include-path search: without a compile database there is nothing to
        search. Suffix matching handles the overwhelmingly common case and
        cleanly declines system headers, which are not in the repository anyway.

        Matching runs on normalised (lower-cased, forward-slash) forms so that
        ``#include "Core/Session.h"`` finds ``core/session.h``, but the value
        returned is the real stored path, which is what opens the file.
        """
        needle = normalise_path(target)
        if not index.norm_paths:
            index.norm_paths = {normalise_path(p): p for p in index.file_ids}
            for norm, orig in index.norm_paths.items():
                index.paths_by_basename[norm.rsplit("/", 1)[-1]].append((norm, orig))
        if needle in index.norm_paths:
            return index.norm_paths[needle]
        # Only paths that end in the same filename can possibly match the
        # suffix. Testing every path in the repository against every #include
        # was a hundred and seventy-five million string comparisons on a
        # thirty-thousand-file tree, and accounted for almost the entire
        # resolution stage.
        base = needle.rsplit("/", 1)[-1]
        matches = [orig for norm, orig in index.paths_by_basename.get(base, ())
                   if norm.endswith("/" + needle)]
        return matches[0] if len(matches) == 1 else None

    # --------------------------------------------------------------- resolve
    def resolve(self, parsed: dict[str, ParsedFile], index: SymbolIndex) -> ResolvedGraph:
        out = ResolvedGraph()
        self._emit_nodes(parsed, index, out)
        for rel_path, pf in parsed.items():
            self._emit_includes(rel_path, index, out)
            self._emit_inherits(rel_path, pf, index, out)
            self._emit_calls(rel_path, pf, index, out)
        self._emit_references(parsed, index, out)
        return out

    def _emit_references(
        self, parsed: dict[str, ParsedFile], index: SymbolIndex, out: ResolvedGraph
    ) -> None:
        """Project "find all references" out of what resolution already decided.

        Calls, inheritance and declarations are not re-resolved here - they are
        read back off the edges just produced, so the reference view and the
        graph view cannot drift apart or disagree about a confidence. Only type
        mentions need resolving, and they go through the same
        ``class_for_type``.

        A reference that does not land on an indexed symbol is dropped. A
        mention of ``std::vector`` or a Win32 handle resolves to nothing this
        repository contains, and listing it would be noise nobody can act on.
        """
        seen: set[tuple] = set()

        def add(symbol_id: str, file_key: str, line: int, kind: str,
                enclosing: str | None, confidence: float, resolution: str | None) -> None:
            # A row with no file is invisible to `find` (which joins `files`)
            # but was still counted by `count_for`, so the two disagreed about
            # how many references a symbol has. Drop it at the source instead.
            if not file_key:
                return
            key = (symbol_id, file_key, line, kind)
            if key in seen:
                return
            seen.add(key)
            out.references.append({
                "repo_id": self.repo_id, "symbol_id": symbol_id, "file_id": file_key,
                "line": line, "kind": kind, "enclosing_id": enclosing,
                "confidence": confidence, "resolution": resolution,
            })

        caller_files = {rec.id: rec.file_id for recs in index.by_qname.values() for rec in recs}

        for edge in out.calls:
            add(edge["callee_key"], caller_files.get(edge["caller_key"], ""),
                int(edge["line"]), "call", edge["caller_key"],
                float(edge["confidence"]), edge.get("resolution"))

        # The line of the derived class, not 0: `redsquirrel refs` promises every row
        # cites a line you can open, and "file:0" is not one.
        lines_by_id = {rec.id: rec.start_line
                       for recs in index.by_qname.values() for rec in recs}
        for edge in out.inherits:
            derived = edge["derived_key"]
            add(edge["base_key"], caller_files.get(derived, ""),
                lines_by_id.get(derived, 0), "inherit", derived,
                float(edge["confidence"]), "inherits")

        # The definition itself is a reference: "find all references" that omits
        # the declaration sends people hunting for it separately.
        for rel_path, records in index.by_file.items():
            file_key = index.file_ids.get(rel_path)
            if not file_key:
                continue
            for rec in records:
                add(rec.id, file_key, rec.start_line, "declaration", None, 1.0, "definition")

        for rel_path, pf in parsed.items():
            file_key = index.file_ids.get(rel_path)
            if not file_key:
                continue
            for ref in getattr(pf, "references", ()):  # older IR has none
                enclosing = ref.enclosing_qualified_name or ""
                scope = enclosing.rsplit("::", 1)[0] if "::" in enclosing else enclosing
                target = index.class_for_type(ref.name, scope)
                if not target:
                    continue
                record = index.classes_by_qname.get(target)
                if record is None:
                    continue
                enclosing_records = index.by_qname.get(enclosing, [])
                add(record.id, file_key, ref.line, ref.kind,
                    enclosing_records[0].id if enclosing_records else None,
                    0.9, "type_name")

    def _emit_nodes(self, parsed: dict[str, ParsedFile], index: SymbolIndex, out: ResolvedGraph) -> None:
        for rel_path, pf in parsed.items():
            fid = index.file_ids[rel_path]
            out.files.append({
                "key": fid, "repo_id": self.repo_id, "rel_path": rel_path,
                "language": pf.language.value, "name": rel_path.rsplit("/", 1)[-1],
            })
            for rec in index.by_file.get(rel_path, []):
                if rec.kind in (SymbolKind.CLASS, SymbolKind.STRUCT):
                    out.classes.append({
                        "key": rec.id, "repo_id": self.repo_id, "file_key": fid,
                        "name": rec.name, "qualified_name": rec.qualified_name,
                        "kind": rec.kind.value, "rel_path": rel_path,
                        "start_line": rec.start_line, "end_line": rec.end_line,
                    })
                else:
                    out.functions.append({
                        "key": rec.id, "repo_id": self.repo_id, "file_key": fid,
                        "name": rec.name, "qualified_name": rec.qualified_name,
                        "signature": rec.signature, "rel_path": rel_path,
                        "start_line": rec.start_line, "end_line": rec.end_line,
                        "is_method": rec.kind == SymbolKind.METHOD,
                    })
                    owner = self._owning_class(rec, index)
                    if owner is not None:
                        out.method_links.append({
                            "repo_id": self.repo_id,
                            "class_key": owner.id, "function_key": rec.id,
                        })

    @staticmethod
    def _owning_class(rec: SymbolRecord, index: SymbolIndex) -> SymbolRecord | None:
        if "::" not in rec.qualified_name:
            return None
        owner_qname = rec.qualified_name.rsplit("::", 1)[0]
        candidates = [
            c for c in index.by_qname.get(owner_qname, [])
            if c.kind in (SymbolKind.CLASS, SymbolKind.STRUCT)
        ]
        if candidates:
            return candidates[0]
        owner_name = owner_qname.rsplit("::", 1)[-1]
        by_name = index.classes_by_name.get(owner_name, [])
        return by_name[0] if len(by_name) == 1 else None

    def _emit_includes(self, rel_path: str, index: SymbolIndex, out: ResolvedGraph) -> None:
        src_key = index.file_ids[rel_path]
        for target in index.includes.get(rel_path, ()):  # already resolved to repo paths
            out.includes.append({
                "repo_id": self.repo_id,
                "src_key": src_key, "dst_key": index.file_ids[target],
                "is_system": False, "line": 0,
            })

    def _emit_inherits(
        self, rel_path: str, pf: ParsedFile, index: SymbolIndex, out: ResolvedGraph
    ) -> None:
        for rel in pf.inherits:
            derived = index.by_qname.get(rel.derived_qualified_name, [])
            if not derived:
                continue
            base_qname = rel.base_name.split("<")[0].strip()  # drop template args
            exact = [c for c in index.by_qname.get(base_qname, [])
                     if c.kind in (SymbolKind.CLASS, SymbolKind.STRUCT)]
            if not exact and "::" in rel.derived_qualified_name:
                # `class Derived : public Base` inside `namespace ns` writes the
                # base unqualified, but the base's own qualified name is
                # `ns::Base`. Try the deriving class's namespace before falling
                # back to a bare name match, so a same-namespace base resolves
                # exactly (1.0) instead of heuristically (0.8).
                scoped = rel.derived_qualified_name.rsplit("::", 1)[0] + "::" + base_qname
                exact = [c for c in index.by_qname.get(scoped, [])
                         if c.kind in (SymbolKind.CLASS, SymbolKind.STRUCT)]
            if exact:
                bases, conf = exact[:1], 1.0
            else:
                simple = index.classes_by_name.get(base_qname.rsplit("::", 1)[-1], [])
                if len(simple) == 1:
                    bases, conf = simple, 0.8
                elif simple:
                    bases, conf = simple[:AMBIGUOUS_FANOUT], 0.4
                else:
                    continue  # external or system base class
            for base in bases:
                out.inherits.append({
                    "repo_id": self.repo_id,
                    "derived_key": derived[0].id, "base_key": base.id,
                    "access": rel.access, "confidence": conf,
                })

    @staticmethod
    def _implementation_closure(rel_path: str, index: SymbolIndex) -> set[str]:
        """Include closure, widened to the source files that implement it.

        A .cpp includes headers, but method *definitions* live in the matching
        .cpp. Without pairing ``foo.h`` to ``foo.cpp`` the closure only ever
        contains declarations, so include_closure (0.70) never matched anything
        and calls degraded to global_unique (0.55). Pairing is by basename,
        which is the near-universal C++ convention.
        """
        cached = index.closure_cache.get(rel_path)
        if cached is not None:
            return cached
        closure = set(index.includes.get(rel_path, set()))
        for header in list(closure):
            stem = header.rsplit("/", 1)[-1].rsplit(".", 1)[0]
            matches = index.sources_by_stem.get(stem, ())
            if len(matches) == 1:
                closure.add(matches[0])
                continue
            # `utils.h` has a `utils.cpp` in twelve modules. Basename alone is
            # not an implementation pairing on a large tree - it pulls eleven
            # unrelated files into the closure and turns a resolvable call into
            # an ambiguous one. Prefer a sibling under a parallel directory.
            header_dir = header.rsplit("/", 1)[0] if "/" in header else ""
            header_tail = header_dir.split("/")[-1] if header_dir else ""
            siblings = [m for m in matches
                        if (m.rsplit("/", 1)[0] if "/" in m else "") == header_dir]
            if not siblings and header_tail:
                siblings = [m for m in matches
                            if ("/" + header_tail + "/") in ("/" + m)]
            if len(siblings) == 1:
                closure.add(siblings[0])
        index.closure_cache[rel_path] = closure
        return closure

    def _emit_calls(
        self, rel_path: str, pf: ParsedFile, index: SymbolIndex, out: ResolvedGraph
    ) -> None:
        closure = self._implementation_closure(rel_path, index)
        for call in pf.call_sites:
            if call.enclosing_qualified_name is None:
                continue  # call at file scope (static init); not useful for V1
            callers = index.by_qname.get(call.enclosing_qualified_name, [])
            if not callers:
                continue
            caller = index.definitions(callers)[0]
            targets = self._resolve_callee(call, rel_path, closure, index)
            if not targets:
                out.unresolved_calls += 1
                continue
            for target, rule in targets:
                out.calls.append({
                    "repo_id": self.repo_id,
                    "caller_key": caller.id, "callee_key": target.id, "line": call.line,
                    "confidence": CONFIDENCE[rule], "resolution": rule,
                })

    def _resolve_callee(
        self, call: Any, rel_path: str, closure: set[str], index: SymbolIndex
    ) -> list[tuple[SymbolRecord, str]]:
        """Pick the callee, strongest evidence first.

        The order matters more than the rules do. An explicit receiver or an
        explicit qualification is direct evidence about *which* class is meant;
        "there is a function of that name in this file" is a coincidence that
        happens to be right most of the time on a small codebase and wrong
        constantly on a large one, because every class has an ``update``.
        """
        resolved = getattr(call, "resolved_qualified_name", None)
        if resolved:
            exact = index.by_qname.get(resolved, [])
            if exact:
                definitions = index.definitions(exact)
                return [(definitions[0] if definitions else exact[0], "clang")]

        written = call.callee_name
        name = written.rsplit("::", 1)[-1]
        # Cheap existence check first. A call into the standard library has no
        # symbol of that name anywhere and must not cost a list build.
        if name not in index.by_name:
            return []

        enclosing = call.enclosing_qualified_name or ""
        enclosing_class = enclosing.rsplit("::", 1)[0] if "::" in enclosing else ""

        # 1. Written qualified: `Base::init()`, `ns::helper()`. The qualifier is
        #    an explicit statement of intent, so it outranks everything else.
        if "::" in written:
            qualifier = written.rsplit("::", 1)[0]
            owner = index.class_for_type(qualifier, enclosing_class or enclosing)
            if owner:
                found = _narrow_by_arity(index.method_on(owner, name),
                                         getattr(call, "arg_count", -1))
                if len(found) == 1:
                    return [(found[0], "qualified_name")]
            candidates = index.functions_named(name)
            exact = [c for c in candidates if c.qualified_name == written]
            if len(exact) == 1:
                return [(exact[0], "qualified_name")]
            scoped = [c for c in candidates
                      if c.qualified_name.endswith("::" + written)]
            if len(scoped) == 1:
                return [(scoped[0], "qualified_name")]

        # 2. Called through something. Work out what that something is.
        if call.receiver_hint:
            owner_qname = self._receiver_owner(call, index, enclosing, enclosing_class)
            if owner_qname:
                found = _narrow_by_arity(index.method_on(owner_qname, name),
                                         getattr(call, "arg_count", -1))
                if len(found) == 1:
                    rule = ("receiver_class"
                            if _receiver_class(call.receiver_hint) == owner_qname.rsplit("::", 1)[-1]
                            else "receiver_type")
                    return [(found[0], rule)]
            # A receiver we could not identify is NOT an invitation to guess the
            # same-file definition: `peer_->update()` in Widget.cpp is precisely
            # the case where the same-file `Widget::update` is the wrong answer.
        else:
            # 3. Unqualified, no receiver, inside a class: an implicit this->.
            if enclosing_class:
                found = _narrow_by_arity(index.method_on(enclosing_class, name),
                                         getattr(call, "arg_count", -1))
                if len(found) == 1:
                    return [(found[0], "method_of_scope")]

            candidates = index.functions_named(name)
            same_file = [c for c in candidates if c.rel_path == rel_path]
            if len(same_file) == 1:
                return [(same_file[0], "same_file")]

            # C++ looks names up in the enclosing namespaces before anywhere
            # else, innermost first. Without this, `helper()` called from
            # `mod012::Widget::init` is indistinguishable from the `helper()`
            # in the other ninety-nine modules.
            scope_parts = enclosing.split("::")[:-1]
            for cut in range(len(scope_parts), 0, -1):
                prefix = "::".join(scope_parts[:cut]) + "::"
                in_scope = [c for c in candidates
                            if c.qualified_name == prefix + name]
                if len(in_scope) == 1:
                    return [(in_scope[0], "namespace_scope")]

        candidates = _narrow_by_arity(index.functions_named(name), getattr(call, "arg_count", -1))
        if not candidates:
            return []
        in_closure = [c for c in candidates if c.rel_path in closure]
        if len(in_closure) == 1:
            return [(in_closure[0], "include_closure")]

        if len(candidates) == 1:
            return [(candidates[0], "global_unique")]

        ranked = sorted(candidates, key=lambda c: (c.rel_path not in closure, c.rel_path))
        return [(c, "ambiguous") for c in ranked[:AMBIGUOUS_FANOUT]]

    @staticmethod
    def _receiver_owner(
        call: Any, index: SymbolIndex, enclosing: str, enclosing_class: str
    ) -> str | None:
        """The class a call's receiver refers to, or None.

        Four cases, in the order they are worth trying: `this`, a local variable
        in the enclosing function, a member of the enclosing class, and finally
        the receiver text read as a class name (which covers the singleton
        idiom, `Logger::instance().info()`).
        """
        hint = call.receiver_hint.strip()

        if hint in ("this", "(*this)", "*this"):
            return enclosing_class or None

        bare = hint.rstrip("*& \t")
        if enclosing:
            local = index.local_types.get(enclosing, {}).get(bare)
            if local:
                found = index.class_for_type(local, enclosing_class or enclosing)
                if found:
                    return found
        if enclosing_class:
            member = index.member_types.get(enclosing_class, {}).get(bare)
            if member:
                found = index.class_for_type(member, enclosing_class)
                if found:
                    return found
            # Inherited members: the declaration lives on a base class.
            for base in index.bases.get(enclosing_class, ()):
                inherited = index.member_types.get(base, {}).get(bare)
                if inherited:
                    found = index.class_for_type(inherited, base)
                    if found:
                        return found

        return index.class_for_type(_receiver_class(hint), enclosing_class or enclosing)
