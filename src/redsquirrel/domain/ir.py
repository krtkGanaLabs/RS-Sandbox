"""Parser intermediate representation.

This is the contract between ``redsquirrel.ingest.parsers`` and everything downstream.
Both the tree-sitter backend and the (later) libclang backend emit exactly these
types, which is what makes the backend swappable without touching the graph,
retrieval or agent layers.

Relations here are *unresolved*: a call site carries the callee's written name,
not a symbol id. Turning names into edges is ``redsquirrel.ingest.resolver``'s job,
because that step needs cross-file knowledge a single-file parser cannot have.
"""

from __future__ import annotations

from dataclasses import dataclass, field
from enum import Enum

from redsquirrel.domain.models import Language, SymbolKind


@dataclass(frozen=True, slots=True)
class SourceSpan:
    start_line: int  # 1-based, inclusive
    start_col: int
    end_line: int  # 1-based, inclusive
    end_col: int


@dataclass(slots=True)
class SymbolIR:
    kind: SymbolKind
    name: str
    qualified_name: str
    """Best-effort ``Namespace::Class::method``. tree-sitter builds this from
    enclosing scopes; it is not guaranteed to match the mangled/true name."""
    span: SourceSpan
    signature: str | None = None
    parent_qualified_name: str | None = None
    is_definition: bool = True
    """False for declarations (prototypes in headers). Declarations still
    produce a node so header-only references resolve, but definitions win when
    both exist."""


@dataclass(slots=True)
class IncludeIR:
    target: str
    """Literal text between the quotes or angle brackets, e.g. ``core/foo.h``."""
    is_system: bool
    line: int


@dataclass(slots=True)
class CallSiteIR:
    callee_name: str
    """Written name at the call site: ``doThing``, ``obj.doThing``, ``ns::doThing``."""
    enclosing_qualified_name: str | None
    line: int
    receiver_hint: str | None = None
    """Text before the ``.`` or ``->``, when present. Used by the resolver to
    narrow overloads to a class without full type inference."""
    arg_count: int = -1
    """How many arguments were written, or -1 if it could not be counted.

    Overloads are the largest single source of ambiguity on real C++ - 44% of
    call edges on Dear ImGui - and argument count separates most of them without
    any type inference. -1 means "unknown", which must never be used to exclude
    a candidate."""
    resolved_qualified_name: str | None = None
    """Compiler-resolved target when emitted by libclang."""


@dataclass(slots=True)
class VariableIR:
    """A declared variable, and the type it was written with.

    This is what makes ``peer_->update()`` resolvable. Without it the resolver
    sees the receiver text ``peer_``, finds no class of that name, and falls
    through to matching ``update`` by bare name against the whole repository -
    which on a large codebase means dozens of candidates and no answer.

    The type is the *written* type, not a resolved one. Templates and ``auto``
    are recorded as written and simply fail to match later, which is the honest
    outcome without a compiler front end.
    """

    name: str
    type_name: str
    scope_qualified_name: str | None
    """The owning class for a member, the enclosing function for a local."""
    is_member: bool
    line: int


@dataclass(slots=True)
class ReferenceIR:
    """A place a name is mentioned, for "find all references".

    Only *type* mentions are collected here. Calls, inheritance and declarations
    are already in the IR and are projected into references at resolve time
    rather than parsed twice - deriving them from resolution guarantees the two
    views can never disagree about what an edge means.

    Bare value identifiers are deliberately not collected. They overwhelmingly
    name local variables, which are not indexed symbols, so under the
    resolves-to-an-indexed-symbol rule they would all be discarded after costing
    a walk of every identifier in the repository.
    """

    name: str
    kind: str
    """type | call | inherit | declaration"""
    enclosing_qualified_name: str | None
    line: int


@dataclass(slots=True)
class InheritIR:
    derived_qualified_name: str
    base_name: str
    access: str = "public"
    line: int = 0


@dataclass(slots=True)
class ParseDiagnostic:
    line: int
    message: str


@dataclass(slots=True)
class ParsedFile:
    rel_path: str
    language: Language
    backend: str
    parser_version: str
    symbols: list[SymbolIR] = field(default_factory=list)
    includes: list[IncludeIR] = field(default_factory=list)
    call_sites: list[CallSiteIR] = field(default_factory=list)
    inherits: list[InheritIR] = field(default_factory=list)
    variables: list[VariableIR] = field(default_factory=list)
    references: list[ReferenceIR] = field(default_factory=list)
    diagnostics: list[ParseDiagnostic] = field(default_factory=list)

    @property
    def has_errors(self) -> bool:
        return bool(self.diagnostics)
