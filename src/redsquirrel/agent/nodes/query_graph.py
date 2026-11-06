"""Expand the seed symbols through the knowledge graph.

Runs only when the intent needs relationships. Skipping it for a simple "where
is X" saves a graph query and, more importantly, keeps irrelevant edges out
of a context window that has no room for them.
"""

from __future__ import annotations

from collections.abc import Callable

from redsquirrel.agent.state import AgentDeps, AgentState
from redsquirrel.errors import GraphUnavailable
from redsquirrel.logging import get_logger

log = get_logger(__name__)


def make_query_graph(deps: AgentDeps) -> Callable[[AgentState], dict]:
    def query_graph(state: AgentState) -> dict:
        seeds = state.get("seed_symbols") or []
        if not seeds:
            return {"graph_facts": [], "graph_symbols": []}
        try:
            expansion = deps.expander.around_symbols(state["repo_id"], seeds)  # type: ignore[arg-type]
        except GraphUnavailable as exc:
            # The graph is an enhancement, not a dependency. A question that can
            # be answered from source excerpts alone still gets answered.
            log.warning("graph unavailable, continuing without it: %s", exc)
            return {"graph_facts": [], "graph_symbols": [], "error": str(exc)}

        facts = [
            {"subject": f.subject, "relation": f.relation, "obj": f.obj,
             "confidence": f.confidence, "rel_path": f.rel_path, "line": f.line}
            for f in expansion.facts
        ]
        log.debug("graph expansion: %d facts, %d neighbours", len(facts),
                  len(expansion.neighbour_qnames))
        return {
            "graph_facts": facts,
            "graph_symbols": list(dict.fromkeys(expansion.neighbour_qnames))[:10],
        }

    return query_graph
