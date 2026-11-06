"""Types describing what was retrieved and what was sent to the model.

``ContextBundle`` is the single object handed to the LLM layer. Nothing else may
reach the prompt, which is what keeps 'small model context' enforceable rather
than aspirational.
"""

from __future__ import annotations

from dataclasses import dataclass, field
from enum import Enum

from redsquirrel.domain.ids import FileId, SymbolId


class ChunkSource(str, Enum):
    PINNED = "pinned"
    """User explicitly attached this file. Never evicted by the budgeter."""
    LEXICAL = "lexical"
    GRAPH = "graph"
    NEIGHBOUR = "neighbour"


@dataclass(slots=True)
class CodeChunk:
    file_id: FileId
    rel_path: str
    start_line: int
    end_line: int
    text: str
    source: ChunkSource
    score: float = 0.0
    symbol_id: SymbolId | None = None
    symbol_name: str | None = None
    token_count: int = 0

    @property
    def token_estimate(self) -> int:
        return self.token_count


@dataclass(slots=True)
class GraphFact:
    """One relationship rendered as a short line of text for the prompt.

    Graph results are flattened to sentences rather than injected as JSON: the
    8B model follows prose facts far more reliably than nested structures, and
    it costs fewer tokens.
    """

    subject: str
    relation: str
    obj: str
    confidence: float = 1.0
    rel_path: str | None = None
    line: int | None = None

    def render(self) -> str:
        suffix = "" if self.confidence >= 0.99 else f" (confidence {self.confidence:.2f})"
        return f"{self.subject} {self.relation} {self.obj}{suffix}"


@dataclass(slots=True)
class Citation:
    """What the UI shows under an answer: which files and graph entities were used."""

    rel_path: str
    start_line: int | None = None
    end_line: int | None = None
    symbol_name: str | None = None
    source: ChunkSource = ChunkSource.LEXICAL


@dataclass(slots=True)
class ContextBundle:
    chunks: list[CodeChunk] = field(default_factory=list)
    facts: list[GraphFact] = field(default_factory=list)
    citations: list[Citation] = field(default_factory=list)
    token_estimate: int = 0
    token_budget: int = 0
    dropped_chunks: int = 0
    """Non-zero means retrieval found more than the budget allowed. Surfaced in
    the UI so a thin answer is explainable rather than mysterious."""
    degraded_reasons: list[str] = field(default_factory=list)
