"""Typed inputs and outputs for the public CairnCore surface."""

from __future__ import annotations

import json
from typing import Any, Literal

from dataclasses import field

from redsquirrel.domain.records import record, to_plain


@record
class OpenRepoRequest:
    root_path: str
    name: str | None = None


@record
class RepoSummary:
    id: str
    name: str
    root_path: str
    parser_backend: str
    last_indexed_at: str | None = None
    files: int = 0
    symbols: int = 0


@record
class IndexRequest:
    full: bool = False
    max_files: int | None = None


@record
class FileEntry:
    rel_path: str
    language: str
    size_bytes: int
    parse_status: str


@record
class FileContent:
    rel_path: str
    start_line: int
    end_line: int
    total_lines: int
    truncated: bool
    text: str


@record
class NewConversation:
    repo_id: str
    title: str = "New conversation"


@record
class AskRequest:
    question: str
    mode: str = "ask"
    """``ask`` (read only) or ``build`` (plan, then reviewed edits)."""
    model: str = ""
    """``provider:model``; empty uses the ``answer`` profile."""

    def __post_init__(self) -> None:
        if not self.question:
            raise ValueError("question must not be empty")
        if self.mode not in ("ask", "build"):
            raise ValueError("mode must be 'ask' or 'build'")


@record
class Citation:
    rel_path: str
    start_line: int | None = None
    end_line: int | None = None
    symbol_name: str | None = None
    source: str = "lexical"


@record
class AskResponse:
    status: Literal["completed", "awaiting_approval", "cancelled"]
    answer: str = ""
    citations: list[Citation] = field(default_factory=list)
    intent: str | None = None
    proposal_id: str | None = None
    trace_id: str | None = None
    context_tokens: int = 0
    dropped_chunks: int = 0
    final_payload: dict[str, Any] = field(default_factory=dict)
    context_provenance: list[dict[str, Any]] = field(default_factory=list)
    degraded_reasons: list[str] = field(default_factory=list)
    interrupt: dict[str, Any] | None = None


@record
class ResumeRequest:
    decision: Literal["approve", "reject", "revise"]
    note: str = ""


@record
class PinRequest:
    rel_path: str


@record
class GraphQueryRequest:
    name: str
    params: dict[str, Any] = field(default_factory=dict)


@record
class HealthResponse:
    ok: bool
    sqlite: bool
    model: bool
    graph: bool
    graph_backend: str = "sqlite"
    model_error: str | None = None
    model_path: str
    model_sha256: str | None = None
    n_ctx: int
    n_gpu_layers: int
    agent_budget: int = 2
    low_ram_mode: bool = True
    approved_models: list[str] = field(default_factory=list)
    graph_error: str | None = None
    parser_backend: str = "treesitter"
    version: str = "0.1.0"


def to_json(value: Any) -> str:
    return json.dumps(value, default=to_plain, ensure_ascii=False, separators=(",", ":"))
