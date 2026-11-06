"""Assemble the bounded context. The last step before anything reaches the model."""

from __future__ import annotations

from collections.abc import Callable
from pathlib import Path

from redsquirrel.agent.state import AgentDeps, AgentState, bundle_to_state
from redsquirrel.domain.retrieval import GraphFact
from redsquirrel.logging import get_logger
from redsquirrel.retrieval.context_builder import RetrievalInput

log = get_logger(__name__)


def make_build_context(deps: AgentDeps) -> Callable[[AgentState], dict]:
    def build_context(state: AgentState) -> dict:
        repo_id = state["repo_id"]
        symbol_hits = []
        for hit in state.get("symbol_hits", []):
            symbol = deps.symbols.get(hit["symbol_id"]) if hit.get("symbol_id") else None
            if symbol is not None:
                symbol_hits.append((symbol, hit.get("score", 0.0)))

        graph_symbols = []
        for qname in state.get("graph_symbols", []):
            found = deps.symbols.by_qualified_name(repo_id, qname)  # type: ignore[arg-type]
            if found:
                graph_symbols.append(found[0])

        bundle = deps.context_builder.build(
            RetrievalInput(
                repo_id=repo_id,  # type: ignore[arg-type]
                root=Path(state["repo_root"]),
                pinned_paths=state.get("pinned_paths", []),
                symbol_hits=symbol_hits,
                graph_symbols=graph_symbols,
                facts=[GraphFact(**f) for f in state.get("graph_facts", [])],
            )
        )
        if deps.recorder:
            deps.recorder.trace.context_tokens = bundle.token_estimate
        log.info(
            "context: %d chunks, %d facts, ~%d/%d tokens, %d dropped",
            len(bundle.chunks), len(bundle.facts), bundle.token_estimate,
            bundle.token_budget, bundle.dropped_chunks,
        )
        return {
            "context": bundle_to_state(bundle),
            "citations": bundle_to_state(bundle)["citations"],
        }

    return build_context
