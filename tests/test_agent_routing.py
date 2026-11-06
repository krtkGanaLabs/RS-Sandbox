"""The routing decisions, tested without a model or a database.

These are the guarantees the whole change-safety story rests on, so they are
tested as pure functions rather than only through an end-to-end run.
"""

from __future__ import annotations

from redsquirrel.agent.graph import (
    _route_after_approval,
    _route_after_context,
    _route_after_propose,
    _route_after_seed,
)
from redsquirrel.agent.nodes.classify_intent import _heuristic
from redsquirrel.agent.state import APPROVE, REJECT, REVISE


def test_intent_heuristics() -> None:
    assert _heuristic("please refactor SessionManager::reconnect") == "modify"
    assert _heuristic("what calls SessionManager::send?") == "trace"
    assert _heuristic("where is Transport defined") == "locate"
    assert _heuristic("how does the retry logic behave") is None  # falls through to the model


def test_graph_is_skipped_when_not_needed() -> None:
    assert _route_after_seed({"needs_graph": False}) == "build_context"
    assert _route_after_seed({"needs_graph": True}) == "query_graph"


def test_modify_intent_goes_to_proposal_not_answer() -> None:
    assert _route_after_context({"intent": "modify"}) == "propose_change"
    assert _route_after_context({"intent": "explain"}) == "answer"


def test_failed_proposal_never_reaches_approval() -> None:
    assert _route_after_propose({"error": "no_code_block"}) == "finalize"
    assert _route_after_propose({}) == "finalize"
    assert _route_after_propose({"proposal_id": "p1"}) == "await_approval"


def test_only_approve_reaches_apply() -> None:
    assert _route_after_approval({"decision": APPROVE}) == "apply_change"
    assert _route_after_approval({"decision": REJECT}) == "finalize"
    assert _route_after_approval({"decision": REVISE, "revision_count": 1}) == "propose_change"


def test_revision_limit_stops_the_loop() -> None:
    assert _route_after_approval({"decision": REVISE, "revision_count": 2}) == "finalize"


def test_unknown_decision_defaults_to_not_applying() -> None:
    assert _route_after_approval({"decision": "something-else"}) == "finalize"
    assert _route_after_approval({}) == "finalize"
