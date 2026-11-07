"""Application entities persisted in SQLite."""

from __future__ import annotations

from dataclasses import dataclass, field
from datetime import datetime
from enum import Enum

from redsquirrel.domain.ids import (
    ConversationId,
    FileId,
    MessageId,
    RepoId,
    RunId,
    SymbolId,
)


class Language(str, Enum):
    CPP = "cpp"
    C = "c"
    HEADER = "cpp_header"
    DOC = "doc"
    """Markdown, reStructuredText, plain text: indexed, never parsed for code."""
    BUILD = "build"
    """CMakeLists.txt, *.sln, meson.build: read as documents, because what
    someone asks of them ("how do I build this") is answered by their text."""
    UNKNOWN = "unknown"


class SymbolKind(str, Enum):
    """Searchable C/C++ declarations emitted by either parser backend."""

    CLASS = "class"
    STRUCT = "struct"
    FUNCTION = "function"
    METHOD = "method"
    TEMPLATE = "template"
    CONCEPT = "concept"
    MACRO = "macro"
    MODULE = "module"
    SECTION = "section"
    """A document heading and the lines beneath it. Carried in `symbols` so it
    inherits symbol search, file outlines and range slicing rather than
    duplicating three mechanisms for documents."""


class ParseStatus(str, Enum):
    PENDING = "pending"
    OK = "ok"
    PARTIAL = "partial"
    FAILED = "failed"
    SKIPPED = "skipped"


class IndexStatus(str, Enum):
    QUEUED = "queued"
    SCANNING = "scanning"
    PARSING = "parsing"
    RESOLVING = "resolving"
    WRITING_GRAPH = "writing_graph"
    COMPLETED = "completed"
    FAILED = "failed"
    CANCELLED = "cancelled"


class Role(str, Enum):
    USER = "user"
    ASSISTANT = "assistant"
    SYSTEM = "system"


@dataclass(slots=True)
class Repository:
    id: RepoId
    name: str
    root_path: str
    created_at: datetime
    parser_backend: str = "treesitter"
    last_indexed_at: datetime | None = None


@dataclass(slots=True)
class SourceFile:
    id: FileId
    repo_id: RepoId
    rel_path: str
    language: Language
    size_bytes: int
    sha256: str
    mtime_ns: int
    parse_status: ParseStatus = ParseStatus.PENDING
    parse_error: str | None = None
    indexed_at: datetime | None = None


@dataclass(slots=True)
class Symbol:
    """A class or function. This row is the graph node; holding it here means
    lexical search and file-range slicing never need a graph round trip."""

    id: SymbolId
    repo_id: RepoId
    file_id: FileId
    kind: SymbolKind
    name: str
    qualified_name: str
    start_line: int
    end_line: int
    signature: str | None = None
    parent_symbol_id: SymbolId | None = None


@dataclass(slots=True)
class Conversation:
    id: ConversationId
    repo_id: RepoId
    title: str
    created_at: datetime
    updated_at: datetime
    archived: bool = False


@dataclass(slots=True)
class Message:
    id: MessageId
    conversation_id: ConversationId
    role: Role
    content: str
    created_at: datetime
    trace_id: str | None = None
    """Links the message to its observability record: which tools ran, which
    files and graph entities were retrieved, and what context was sent."""


@dataclass(slots=True)
class PinnedContext:
    """Files the user explicitly attached to a conversation. Always included in
    the context bundle ahead of anything retrieval selected."""

    conversation_id: ConversationId
    file_id: FileId
    rel_path: str
    added_at: datetime


@dataclass(slots=True)
class IndexRun:
    id: RunId
    repo_id: RepoId
    status: IndexStatus
    started_at: datetime
    backend: str
    finished_at: datetime | None = None
    files_total: int = 0
    files_parsed: int = 0
    files_failed: int = 0
    symbols_written: int = 0
    edges_written: int = 0
    error: str | None = None
    log: list[str] = field(default_factory=list)
