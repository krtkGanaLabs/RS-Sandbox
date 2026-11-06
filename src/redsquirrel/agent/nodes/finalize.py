"""Terminal node for the change path when nothing is applied."""

from __future__ import annotations

from collections.abc import Callable

from redsquirrel.agent.state import REJECT, AgentDeps, AgentState


def make_finalize(deps: AgentDeps) -> Callable[[AgentState], dict]:
    def finalize(state: AgentState) -> dict:
        if state.get("decision") == REJECT and state.get("proposal_id"):
            deps.proposal_service.reject(state["proposal_id"])
            return {"answer": "Proposal rejected. Nothing was written to disk."}
        if state.get("revision_count", 0) > 0 and not state.get("answer"):
            return {
                "answer": "Reached the revision limit without an accepted change. "
                          "Nothing was written to disk."
            }
        return {}

    return finalize
