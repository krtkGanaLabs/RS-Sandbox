"""The tool-loop workflow: the model gathers its own evidence, a person approves.

Questions go straight to the loop. Change requests are planned first:

    route --question--> tool_loop --(answer)----------------------------> END
      |                    +--(proposal)--> await_approval ...
      +--change--> plan --> await_plan --approve--> step --> await_approval
                     ^          |  +--reject--> END            |   approve -> apply_change (commit)
                     +--revise--+                              |   revise  -> step (with the note)
                                                               |   reject  -> finalize -> END
                          apply_change --more steps--> next_step --> step
                                       --done / failed--> END

The loop and approval nodes are the only new pieces; approval, apply and
finalize are the same nodes the supervisor workflow uses, so both workflows
apply changes through one audited path.
"""

from __future__ import annotations

import json
import re
from collections.abc import Callable
from importlib import resources
from pathlib import Path
from typing import Any

from redsquirrel.agent.figure import build_figure
from redsquirrel.agent.nodes.apply_change import make_apply_change
from redsquirrel.agent.nodes.await_approval import make_await_approval
from redsquirrel.agent.nodes.classify_intent import _heuristic
from redsquirrel.agent.nodes.finalize import make_finalize
from redsquirrel.agent.nodes.propose_change import MAX_REVISIONS
from redsquirrel.agent.runner import END, StateMachine, interrupt
from redsquirrel.agent.state import APPROVE, REJECT, REVISE, AgentDeps, AgentState
from redsquirrel.agent.tool_loop import LoopLimits, run_tool_loop
from redsquirrel.agent.tools.catalog import EDIT, MEMORY, READ, tools_for
from redsquirrel.llm.base import ChatMessage

_CITING_TOOLS = {"read_file", "file_outline"}


def _prompt(name: str) -> str:
    return resources.files("redsquirrel.llm.prompts").joinpath(name).read_text(encoding="utf-8")


def _system_prompt() -> str:
    return _prompt("system_tool_loop.md")


def _messages(state: AgentState) -> list[ChatMessage]:
    messages = [ChatMessage(turn["role"], turn["content"]) for turn in state.get("history", [])
                if turn.get("role") in ("user", "assistant") and turn.get("content")]
    question = state["question"]
    pinned = state.get("pinned_paths") or []
    if state.get("seed_text"):
        question += "\n\n" + state["seed_text"]          # pins are already inside it
    elif pinned:
        question += "\n\nPinned files: " + ", ".join(pinned)
    messages.append(ChatMessage("user", question))
    if state.get("decision") == REVISE:
        note = state.get("revision_note") or "Please revise the change."
        messages.append(ChatMessage("user", f"The reviewer asked for a revision of your "
                                            f"proposal for {state.get('target_path')}: {note}"))
    return messages


def _citations(tool_calls: list[dict[str, Any]]) -> list[dict[str, Any]]:
    seen, out = set(), []
    for call in tool_calls:
        args = call.get("arguments") or {}
        if call.get("error") or call.get("name") not in _CITING_TOOLS or "rel_path" not in args:
            continue
        key = (args["rel_path"], args.get("start_line"), args.get("end_line"))
        if key not in seen:
            seen.add(key)
            out.append({"rel_path": args["rel_path"], "start_line": args.get("start_line"),
                        "end_line": args.get("end_line"), "source": "tool"})
    return out


def _context(deps: AgentDeps, state: AgentState) -> Any:
    ctx = deps.tool_context_factory(state["repo_id"], Path(state["repo_root"]), deps.recorder)
    ctx.proposals = deps.proposal_service
    ctx.conversation_id = state["conversation_id"]
    return ctx


def _on_event(deps: AgentDeps, node: str) -> Callable[[dict[str, Any]], None]:
    def emit(event: dict[str, Any]) -> None:
        if deps.emit:
            from redsquirrel.agent.events import stage_event
            deps.emit(stage_event(node, event.get("name", "")))
    return emit


def _loop_update(state: AgentState, result: Any) -> dict[str, Any]:
    update: dict[str, Any] = {"answer": result.answer, "citations": _citations(result.tool_calls),
                              "decision": "", "proposal_id": ""}
    if result.proposal:
        update.update(proposal_id=str(result.proposal["proposal_id"]),
                      target_path=result.proposal.get("rel_path", ""),
                      proposal_diff=result.proposal,
                      revision_count=state.get("revision_count", 0) + 1)
    return update


def _supersede(deps: AgentDeps, state: AgentState) -> None:
    if state.get("decision") == REVISE and state.get("proposal_id"):
        deps.proposal_service.reject(state["proposal_id"])


_REMEMBER = re.compile(r"\b(remember|keep in mind|note (?:this|that)|save (?:this|that))\b", re.I)


def session_tiers(tiers: set[str], question: str) -> set[str]:
    """Memory writes are offered only when the user asked for them in this message."""
    return tiers | {MEMORY} if _REMEMBER.search(question) else tiers


def make_tool_loop(deps: AgentDeps, tiers: set[str], limits: LoopLimits) -> Callable[[AgentState], dict]:
    def tool_loop(state: AgentState) -> dict:
        _supersede(deps, state)
        allowed = session_tiers(set(state.get("tool_tiers") or tiers), state.get("question", ""))
        result = run_tool_loop(deps.llm, _system_prompt(), _messages(state), tools_for(allowed),
                               _context(deps, state), limits=limits, cancel=deps.cancel_token,
                               on_event=_on_event(deps, "tool_loop"))
        return _loop_update(state, result)

    return tool_loop


# ---------------------------------------------------------------- planning
def parse_plan(text: str) -> dict[str, Any] | None:
    """The plan JSON from a model reply, tolerating a code fence around it."""
    start, end = text.find("{"), text.rfind("}")
    if start < 0 or end <= start:
        return None
    try:
        plan = json.loads(text[start:end + 1])
    except json.JSONDecodeError:
        return None
    steps = plan.get("steps") if isinstance(plan, dict) else None
    if not isinstance(steps, list) or not steps:
        return None
    plan["steps"] = [s for s in steps if isinstance(s, dict) and s.get("goal")]
    return plan if plan["steps"] else None


def make_plan(deps: AgentDeps, limits: LoopLimits) -> Callable[[AgentState], dict]:
    def plan(state: AgentState) -> dict:
        messages = _messages(state)
        if state.get("decision") == REVISE and state.get("plan"):
            messages.append(ChatMessage("user", "Revise this plan: " + json.dumps(state["plan"]) +
                                        "\nReviewer note: " + (state.get("revision_note") or "")))
        result = run_tool_loop(deps.llm, _prompt("system_plan.md"), messages, tools_for({READ}),
                               _context(deps, state), limits=limits, cancel=deps.cancel_token,
                               on_event=_on_event(deps, "plan"))
        parsed = parse_plan(result.answer)
        if parsed is None:  # the model answered instead of planning; show that
            return {"answer": result.answer, "plan": {}, "decision": ""}
        ctx = _context(deps, state)
        figure = build_figure(ctx.graph, state["repo_id"], parsed.get("functions") or []) \
            if getattr(ctx, "graph", None) is not None else None
        return {"plan": parsed, "plan_title": parsed.get("title", ""), "step_index": 0,
                "figure": figure, "decision": "", "citations": _citations(result.tool_calls)}

    return plan


def make_await_plan(deps: AgentDeps) -> Callable[[AgentState], dict]:
    def await_plan(state: AgentState) -> dict:
        response = interrupt({"kind": "plan_approval", "plan": state["plan"],
                              "figure": state.get("figure"),
                              "options": [APPROVE, REJECT, REVISE]}) or {}
        if isinstance(response, str):
            response = {"decision": response}
        decision = response.get("decision", REJECT)
        return {"decision": decision if decision in (APPROVE, REJECT, REVISE) else REJECT,
                "revision_note": response.get("note", "")}

    return await_plan


def make_step(deps: AgentDeps, tiers: set[str], limits: LoopLimits) -> Callable[[AgentState], dict]:
    def step(state: AgentState) -> dict:
        _supersede(deps, state)
        steps = state["plan"]["steps"]
        index = state.get("step_index", 0)
        current = steps[index]
        instruction = (f"Approved plan: {json.dumps(state['plan'])}\n\n"
                       f"Implement step {index + 1} of {len(steps)} only: {current['goal']}\n"
                       f"Files: {', '.join(current.get('files', [])) or 'as needed'}. "
                       "Read the exact lines, then call propose_change once. "
                       "Use a commit message in the team format as the summary.")
        messages = _messages({**state, "question": instruction, "history": []})
        step_tiers = set(state.get("tool_tiers") or tiers)
        result = run_tool_loop(deps.llm, _system_prompt(), messages, tools_for(step_tiers & {READ, EDIT}),
                               _context(deps, state), limits=limits, cancel=deps.cancel_token,
                               on_event=_on_event(deps, f"step {index + 1}"))
        return _loop_update(state, result)

    return step


def _next_step(state: AgentState) -> dict:
    return {"step_index": state.get("step_index", 0) + 1, "decision": "", "proposal_id": "",
            "revision_count": 0}


def _route_start(state: AgentState) -> str:
    return "plan" if state.get("plan_changes") and _heuristic(state["question"]) == "modify" else "ask"


def _after_plan(state: AgentState) -> str:
    return "review" if state.get("plan") else "end"


def _after_plan_review(state: AgentState) -> str:
    return {APPROVE: "start", REVISE: "revise"}.get(state.get("decision", ""), "stop")


def _after_loop(state: AgentState) -> str:
    return "approve" if state.get("proposal_id") else "end"


def _after_step(state: AgentState) -> str:
    return "approve" if state.get("proposal_id") else "skip"


def _after_approval(state: AgentState) -> str:
    if state.get("decision") == APPROVE:
        return "apply"
    if state.get("decision") == REVISE and state.get("revision_count", 0) <= MAX_REVISIONS:
        return "revise_step" if state.get("plan") else "revise"
    return "finalize"


def _after_apply(state: AgentState) -> str:
    plan = state.get("plan") or {}
    more = state.get("step_index", 0) + 1 < len(plan.get("steps", []))
    return "next" if plan and more and not state.get("error") else "end"


def _announced(deps: AgentDeps, name: str, node: Callable[[AgentState], Any]) -> Callable[[AgentState], Any]:
    """Tells the UI which node is starting, so it can show the matching phase."""
    def run(state: AgentState) -> Any:
        if deps.emit:
            from redsquirrel.agent.events import stage_event
            detail = ""
            if name == "step" and state.get("plan"):
                detail = f"{state.get('step_index', 0) + 1} of {len(state['plan']['steps'])}"
            deps.emit(stage_event(name, detail))
        return node(state)
    return run


def build_tool_loop_workflow(deps: AgentDeps, apply_service: Any, checkpointer: Any,
                             tiers: set[str], limits: LoopLimits | None = None) -> StateMachine:
    limits = limits or LoopLimits()
    machine = StateMachine(start="route", checkpoints=checkpointer)
    machine.node("route", lambda state: None)
    nodes = {
        "tool_loop": make_tool_loop(deps, tiers, limits),
        "plan": make_plan(deps, limits),
        "await_plan": make_await_plan(deps),
        "step": make_step(deps, tiers, limits),
        "await_approval": make_await_approval(deps),
        "apply_change": make_apply_change(deps, apply_service),
        "finalize": make_finalize(deps),
    }
    for name, node in nodes.items():
        machine.node(name, _announced(deps, name, node))
    machine.node("next_step", _next_step)
    machine.route("route", _route_start, {"plan": "plan", "ask": "tool_loop"})
    machine.route("tool_loop", _after_loop, {"approve": "await_approval", "end": END})
    machine.route("plan", _after_plan, {"review": "await_plan", "end": END})
    machine.route("await_plan", _after_plan_review, {"start": "step", "revise": "plan", "stop": END})
    machine.route("step", _after_step, {"approve": "await_approval", "skip": "next_step"})
    machine.route("await_approval", _after_approval,
                  {"apply": "apply_change", "revise": "tool_loop", "revise_step": "step",
                   "finalize": "finalize"})
    machine.route("apply_change", _after_apply, {"next": "next_step", "end": END})
    machine.edge("next_step", "step")
    machine.edge("finalize", END)
    return machine.validate()
