"""LangGraph state and the dependency bundle nodes are built from.

The state is a plain TypedDict of concrete values. No live handles (no database
connections, no HTTP clients) are stored in it: state is checkpointed to SQLite
so a run can suspend at the approval interrupt and resume in a later request,
and anything unserialisable would break that.

Dependencies live in ``AgentDeps``, captured by node closures instead.
"""

from __future__ import annotations

from collections.abc import Callable
from dataclasses import dataclass
from typing import Annotated, Any, Literal, TypedDict

from redsquirrel.config import Settings
from redsquirrel.domain.retrieval import ContextBundle
from redsquirrel.llm.base import CancelToken, LlmBackend
from redsquirrel.observability.trace import TraceRecorder
from redsquirrel.retrieval.context_builder import ContextBuilder
from redsquirrel.retrieval.graph_expand import GraphExpander
from redsquirrel.retrieval.search import CodeSearch
from redsquirrel.storage.repositories.chat_repo import ChatDao
from redsquirrel.storage.repositories.file_repo import FileDao
from redsquirrel.storage.repositories.symbol_repo import SymbolDao

Intent = Literal["locate", "explain", "trace", "modify", "general"]

APPROVE = "approve"
REJECT = "reject"
REVISE = "revise"


def _last_wins(_old: Any, new: Any) -> Any:
    return new


class AgentState(TypedDict, total=False):
    # -- request ---------------------------------------------------------
    question: str
    repo_id: str
    repo_root: str
    conversation_id: str
    pinned_paths: list[str]
    history: list[dict[str, str]]

    # -- routing ---------------------------------------------------------
    intent: Intent
    needs_graph: bool

    # -- retrieval -------------------------------------------------------
    seed_symbols: list[str]
    """Qualified names the question is about. Produced by seed_search, consumed
    by query_graph. Kept as names, not objects, so the state stays serialisable."""
    symbol_hits: list[dict[str, Any]]
    graph_facts: list[dict[str, Any]]
    graph_symbols: list[str]
    context: dict[str, Any]
    """Serialised ContextBundle. See ``bundle_to_state``/``state_to_bundle``."""

    # -- output ----------------------------------------------------------
    answer: str
    citations: list[dict[str, Any]]

    # -- change path -----------------------------------------------------
    target_path: str
    change_instruction: str
    proposal_id: str
    proposal_diff: dict[str, Any]
    # -- starting context, found before the model is asked ----------------
    seed_text: str
    seed_files: list[dict[str, Any]]
    seed_tokens: int
    decision: Annotated[str, _last_wins]
    """Set by resuming the interrupt: approve | reject | revise."""
    revision_note: str
    revision_count: int

    # -- diagnostics -----------------------------------------------------
    trace_id: str
    error: str


@dataclass(slots=True)
class AgentDeps:
    """Everything the nodes need. Built once per request by the container."""

    settings: Settings
    llm: LlmBackend
    files: FileDao
    symbols: SymbolDao
    chat: ChatDao
    search: CodeSearch
    expander: GraphExpander
    context_builder: ContextBuilder
    tool_context_factory: Any
    """Callable(repo_id, root, recorder) -> ToolContext."""
    proposal_service: Any
    models: Any = None
    ast_pruner: Any = None
    coding_guidelines: str = ""
    recorder: TraceRecorder | None = None
    cancel_token: CancelToken | None = None
    emit: Callable[[dict[str, Any]], None] | None = None
    """Progress sink for a streaming run, or None for the blocking path.

    Its presence is what switches the answer node from one blocking generate()
    to a token stream, and what makes the graph announce each node as it starts.
    Nodes must treat it as optional: the CLI and the non-streaming endpoint both
    run with it unset.
    """


def bundle_to_state(bundle: ContextBundle) -> dict[str, Any]:
    return {
        "chunks": [
            {"rel_path": c.rel_path, "start_line": c.start_line, "end_line": c.end_line,
             "text": c.text, "source": c.source.value, "score": c.score,
             "symbol_name": c.symbol_name}
            for c in bundle.chunks
        ],
        "facts": [
            {"subject": f.subject, "relation": f.relation, "obj": f.obj,
             "confidence": f.confidence, "rel_path": f.rel_path, "line": f.line}
            for f in bundle.facts
        ],
        "citations": [
            {"rel_path": c.rel_path, "start_line": c.start_line, "end_line": c.end_line,
             "symbol_name": c.symbol_name, "source": c.source.value}
            for c in bundle.citations
        ],
        "token_estimate": bundle.token_estimate,
        "token_budget": bundle.token_budget,
        "dropped_chunks": bundle.dropped_chunks,
        "degraded_reasons": bundle.degraded_reasons,
    }


def state_to_bundle(data: dict[str, Any]) -> ContextBundle:
    from redsquirrel.domain.ids import FileId
    from redsquirrel.domain.retrieval import ChunkSource, Citation, CodeChunk, GraphFact

    return ContextBundle(
        chunks=[
            CodeChunk(
                file_id=FileId(""), rel_path=c["rel_path"], start_line=c["start_line"],
                end_line=c["end_line"], text=c["text"], source=ChunkSource(c["source"]),
                score=c.get("score", 0.0), symbol_name=c.get("symbol_name"),
            )
            for c in data.get("chunks", [])
        ],
        facts=[GraphFact(**f) for f in data.get("facts", [])],
        citations=[
            Citation(rel_path=c["rel_path"], start_line=c.get("start_line"),
                     end_line=c.get("end_line"), symbol_name=c.get("symbol_name"),
                     source=ChunkSource(c.get("source", "lexical")))
            for c in data.get("citations", [])
        ],
        token_estimate=data.get("token_estimate", 0),
        token_budget=data.get("token_budget", 0),
        dropped_chunks=data.get("dropped_chunks", 0),
        degraded_reasons=data.get("degraded_reasons", []),
    )
