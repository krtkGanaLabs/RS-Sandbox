"""The tool-loop workflow: the model gathers its own evidence, a person approves edits.

    tool_loop --(answer)--------------------------------> END
       |
       +--(proposal)--> await_approval --approve--> apply_change --> END
                             |      +---reject---> finalize -----> END
                             +--revise--> tool_loop (with the reviewer's note)

The loop and approval nodes are the only new pieces; approval, apply and
finalize are the same nodes the supervisor workflow uses, so both workflows
apply changes through one audited path.
"""

from __future__ import annotations

from collections.abc import Callable
from importlib import resources
from pathlib import Path
from typing import Any

from redsquirrel.agent.nodes.apply_change import make_apply_change
from redsquirrel.agent.nodes.await_approval import make_await_approval
from redsquirrel.agent.nodes.finalize import make_finalize
from redsquirrel.agent.nodes.propose_change import MAX_REVISIONS
from redsquirrel.agent.runner import END, StateMachine
from redsquirrel.agent.state import APPROVE, REVISE, AgentDeps, AgentState
from redsquirrel.agent.tool_loop import LoopLimits, run_tool_loop
from redsquirrel.agent.tools.catalog import tools_for
from redsquirrel.llm.base import ChatMessage

_CITING_TOOLS = {"read_file", "file_outline"}


def _system_prompt() -> str:
    return resources.files("redsquirrel.llm.prompts").joinpath("system_tool_loop.md").read_text(
        encoding="utf-8")


def _messages(state: AgentState) -> list[ChatMessage]:
    messages = [ChatMessage(turn["role"], turn["content"]) for turn in state.get("history", [])
                if turn.get("role") in ("user", "assistant") and turn.get("content")]
    question = state["question"]
    pinned = state.get("pinned_paths") or []
    if pinned:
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


def make_tool_loop(deps: AgentDeps, tiers: set[str], limits: LoopLimits) -> Callable[[AgentState], dict]:
    def tool_loop(state: AgentState) -> dict:
        if state.get("decision") == REVISE and state.get("proposal_id"):
            deps.proposal_service.reject(state["proposal_id"])  # superseded by the revision
        ctx = deps.tool_context_factory(state["repo_id"], Path(state["repo_root"]), deps.recorder)
        ctx.proposals = deps.proposal_service
        ctx.conversation_id = state["conversation_id"]

        def on_event(event: dict[str, Any]) -> None:
            if deps.emit:
                from redsquirrel.agent.events import stage_event
                deps.emit(stage_event("tool_loop", event.get("name", "")))

        result = run_tool_loop(deps.llm, _system_prompt(), _messages(state), tools_for(tiers), ctx,
                               limits=limits, cancel=deps.cancel_token, on_event=on_event)
        update: dict[str, Any] = {"answer": result.answer, "citations": _citations(result.tool_calls),
                                  "decision": "", "proposal_id": ""}
        if result.proposal:
            update.update(proposal_id=str(result.proposal["proposal_id"]),
                          target_path=result.proposal.get("rel_path", ""),
                          proposal_diff=result.proposal,
                          revision_count=state.get("revision_count", 0) + 1)
        return update

    return tool_loop


def _after_loop(state: AgentState) -> str:
    return "approve" if state.get("proposal_id") else "end"


def _after_approval(state: AgentState) -> str:
    if state.get("decision") == APPROVE:
        return "apply"
    if state.get("decision") == REVISE and state.get("revision_count", 0) <= MAX_REVISIONS:
        return "revise"
    return "finalize"


def build_tool_loop_workflow(deps: AgentDeps, apply_service: Any, checkpointer: Any,
                             tiers: set[str], limits: LoopLimits | None = None) -> StateMachine:
    machine = StateMachine(start="tool_loop", checkpoints=checkpointer)
    machine.node("tool_loop", make_tool_loop(deps, tiers, limits or LoopLimits()))
    machine.node("await_approval", make_await_approval(deps))
    machine.node("apply_change", make_apply_change(deps, apply_service))
    machine.node("finalize", make_finalize(deps))
    machine.route("tool_loop", _after_loop, {"approve": "await_approval", "end": END})
    machine.route("await_approval", _after_approval,
                  {"apply": "apply_change", "revise": "tool_loop", "finalize": "finalize"})
    machine.edge("apply_change", END)
    machine.edge("finalize", END)
    return machine.validate()
