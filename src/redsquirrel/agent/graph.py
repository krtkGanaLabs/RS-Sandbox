"""The V1 workflow.

    START
      v
    classify_intent
      v
    seed_search
      v
    (needs_graph?) --yes--> query_graph --+
      |                                   |
      +--no-------------------------------+
      v
    build_context
      v
    (intent == modify?) --no--> answer --> END
      |
      yes
      v
    propose_change --(no diff / refusal)--> finalize --> END
      v
    await_approval          <-- suspends here, checkpointed
      |
      +-- approve --> apply_change --> END
      +-- revise  --> propose_change   (bounded by MAX_REVISIONS)
      +-- reject  --> finalize --> END

Fixed edges and a small number of explicit conditional branches. The model
chooses an intent label and produces text; it never chooses what the graph does
next. That constraint is why a run can be replayed from its trace and why the
approval interrupt has exactly one predecessor to audit.
"""

from __future__ import annotations

from typing import Any

from redsquirrel.agent.nodes.answer import make_answer
from redsquirrel.agent.nodes.apply_change import make_apply_change
from redsquirrel.agent.nodes.await_approval import make_await_approval
from redsquirrel.agent.nodes.build_context import make_build_context
from redsquirrel.agent.nodes.classify_intent import make_classify_intent
from redsquirrel.agent.nodes.finalize import make_finalize
from redsquirrel.agent.nodes.propose_change import MAX_REVISIONS, make_propose_change
from redsquirrel.agent.nodes.query_graph import make_query_graph
from redsquirrel.agent.nodes.seed_search import make_seed_search
from redsquirrel.agent.state import APPROVE, REVISE, AgentDeps, AgentState
from redsquirrel.logging import get_logger

log = get_logger(__name__)


def _route_after_seed(state: AgentState) -> str:
    return "query_graph" if state.get("needs_graph") else "build_context"


def _route_after_context(state: AgentState) -> str:
    return "propose_change" if state.get("intent") == "modify" else "answer"


def _route_after_propose(state: AgentState) -> str:
    # A refusal, a no-op diff or a missing target ends the run with an
    # explanation rather than presenting an empty diff for approval.
    if state.get("error") or not state.get("proposal_id"):
        return "finalize"
    return "await_approval"


def _route_after_approval(state: AgentState) -> str:
    decision = state.get("decision")
    if decision == APPROVE:
        return "apply_change"
    if decision == REVISE and state.get("revision_count", 0) < MAX_REVISIONS:
        return "propose_change"
    return "finalize"


def _staged(node: str, fn: Any, deps: AgentDeps) -> Any:
    """Announce a node as it starts, when someone is listening.

    Checked per call rather than per build so that a graph compiled before
    ``deps.emit`` was attached still reports progress - and so the blocking path
    pays nothing but one null check per node.
    """
    from redsquirrel.agent.events import stage_event

    def wrapped(state: AgentState) -> Any:
        if deps.emit is not None:
            deps.emit(stage_event(node))
        return fn(state)

    return wrapped


def build_agent_graph(deps: AgentDeps, apply_service: Any, checkpointer: Any) -> Any:
    """Compatibility entry point for the refactored supervisor workflow."""
    from redsquirrel.agent.agent_system import build_refactored_agent_graph

    return build_refactored_agent_graph(deps, apply_service, checkpointer)
