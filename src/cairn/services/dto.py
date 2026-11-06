"""Typed inputs and outputs for the public CairnCore surface."""

from __future__ import annotations

import json
from typing import Any, Literal

from pydantic import BaseModel, Field


class OpenRepoRequest(BaseModel):
    root_path: str
    name: str | None = None


class RepoSummary(BaseModel):
    id: str
    name: str
    root_path: str
    parser_backend: str
    last_indexed_at: str | None = None
    files: int = 0
    symbols: int = 0


class IndexRequest(BaseModel):
    full: bool = False
    max_files: int | None = None


class FileEntry(BaseModel):
    rel_path: str
    language: str
    size_bytes: int
    parse_status: str


class FileContent(BaseModel):
    rel_path: str
    start_line: int
    end_line: int
    total_lines: int
    truncated: bool
    text: str


class NewConversation(BaseModel):
    repo_id: str
    title: str = "New conversation"


class AskRequest(BaseModel):
    question: str = Field(min_length=1)


class Citation(BaseModel):
    rel_path: str
    start_line: int | None = None
    end_line: int | None = None
    symbol_name: str | None = None
    source: str = "lexical"


class AskResponse(BaseModel):
    status: Literal["completed", "awaiting_approval"]
    answer: str = ""
    citations: list[Citation] = Field(default_factory=list)
    intent: str | None = None
    proposal_id: str | None = None
    trace_id: str | None = None
    context_tokens: int = 0
    dropped_chunks: int = 0
    final_payload: dict[str, Any] = Field(default_factory=dict)
    context_provenance: list[dict[str, Any]] = Field(default_factory=list)
    degraded_reasons: list[str] = Field(default_factory=list)
    interrupt: dict[str, Any] | None = None


class ResumeRequest(BaseModel):
    decision: Literal["approve", "reject", "revise"]
    note: str = ""


class PinRequest(BaseModel):
    rel_path: str


class GraphQueryRequest(BaseModel):
    name: str
    params: dict[str, Any] = Field(default_factory=dict)


class HealthResponse(BaseModel):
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
    approved_models: list[str] = Field(default_factory=list)
    graph_error: str | None = None
    parser_backend: str = "hybrid"
    libclang: bool = False
    parser_degraded: str | None = None
    version: str = "0.1.0"


def to_json(value: Any) -> str:
    def convert(item: Any) -> Any:
        if isinstance(item, BaseModel):
            return item.model_dump(mode="json")
        raise TypeError(f"{type(item).__name__} is not JSON serializable")

    return json.dumps(value, default=convert, ensure_ascii=False, separators=(",", ":"))
