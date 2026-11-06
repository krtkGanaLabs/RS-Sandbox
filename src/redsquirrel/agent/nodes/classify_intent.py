"""Decide what kind of question this is.

A single-token classification rather than free-form planning. The model picks a
label; the graph decides what happens next. That is the difference between a
deterministic workflow and an autonomous agent, and it is what makes the run
reproducible enough to debug.

A heuristic pre-pass handles the unambiguous cases without an inference call,
which matters because on CPU an 8B model costs a second or two per turn.
"""

from __future__ import annotations

import re
from collections.abc import Callable
from importlib import resources

from redsquirrel.agent.state import AgentDeps, AgentState, Intent
from redsquirrel.logging import get_logger

log = get_logger(__name__)

_MODIFY = re.compile(
    r"\b(change|modify|edit|fix|refactor|rename|add|implement|remove|replace|patch|rewrite)\b", re.I
)
_TRACE = re.compile(
    r"\b(call(s|ed|er|ers|ing)?|invoke|inherit|derive|subclass|base class|include(s|d)?|"
    r"depend|impact|affect|breaks?|who uses)\b", re.I
)
_LOCATE = re.compile(r"\b(where|which file|find|locate|defined)\b", re.I)

_VALID: set[str] = {"locate", "explain", "trace", "modify", "general"}


def _heuristic(question: str) -> Intent | None:
    if _MODIFY.search(question):
        return "modify"
    if _TRACE.search(question):
        return "trace"
    if _LOCATE.search(question):
        return "locate"
    return None


def make_classify_intent(deps: AgentDeps) -> Callable[[AgentState], dict]:
    template = resources.files("redsquirrel.llm.prompts").joinpath("classify_intent.md").read_text(
        encoding="utf-8"
    )

    def classify_intent(state: AgentState) -> dict:
        question = state["question"]
        intent = _heuristic(question)
        if intent is None:
            completion = deps.llm.generate(
                template.format(question=question), options={}, temperature=0.0,
                num_predict=5, cancel=getattr(deps, "cancel_token", None)
            )
            raw = completion.text.strip().lower().split()[0] if completion.text.strip() else ""
            intent = raw if raw in _VALID else "explain"  # type: ignore[assignment]
        if deps.recorder:
            deps.recorder.trace.intent = intent
        log.debug("intent=%s for %r", intent, question[:80])
        return {"intent": intent, "needs_graph": intent in ("trace", "explain", "modify")}

    return classify_intent
