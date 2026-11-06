"""The human-in-the-loop interrupt.

This is where the run genuinely suspends. ``interrupt()`` raises out of the
graph; LangGraph checkpoints the state to SQLite and the HTTP request returns
the diff to the UI. Nothing further executes until someone resumes the same
thread with ``Resume({"decision": ...})``.

Doing it this way rather than "finish the run, then ask" is what makes REVISE
possible: on resume the graph is still standing at this node with the full
retrieval context intact, so a revision costs one more generation instead of a
complete re-run from the original question.
"""

from __future__ import annotations

from collections.abc import Callable

from redsquirrel.agent.state import APPROVE, REJECT, REVISE, AgentDeps, AgentState
from redsquirrel.config import agent_runtime_limits
from redsquirrel.logging import get_logger

log = get_logger(__name__)


def make_await_approval(deps: AgentDeps) -> Callable[[AgentState], dict]:
    def await_approval(state: AgentState) -> dict:
        from redsquirrel.agent.runner import interrupt

        limits = agent_runtime_limits(deps.settings)
        payload = {
            "kind": "change_approval",
            "proposal_id": state.get("proposal_id"),
            "rel_path": state.get("target_path"),
            "diff": state.get("proposal_diff"),
            "revision_count": state.get("revision_count", 0),
            "recursion_limit": limits.recursion_limit_base,
            "options": [APPROVE, REJECT, REVISE],
        }
        log.info("suspending for approval of proposal %s", state.get("proposal_id"))

        # Blocks here. The value returned is whatever the caller passes to
        # Resume(...) when the user clicks a button.
        response = interrupt(payload)

        if isinstance(response, str):
            response = {"decision": response}
        decision = (response or {}).get("decision", REJECT)
        if decision not in (APPROVE, REJECT, REVISE):
            decision = REJECT
        return {
            "decision": decision,
            "revision_note": (response or {}).get("note", ""),
        }

    return await_approval
