"""The agentic loop: the model calls tools until it can answer.

Tools run locally and cost no tokens; only the model turns do. So the loop is
built around keeping turns few and small:

* the system prompt and tool list form a stable prefix that providers cache,
* identical calls in one run are answered from a per-run cache,
* every result is capped before it goes back to the model,
* rounds and model calls are bounded; at the limit the model is asked to
  answer with what it has, with no tools offered.

An edit tool never writes. When ``propose_change`` succeeds the loop stops and
returns the proposal id; the workflow's approval step takes it from there.
"""

from __future__ import annotations

import json
from collections.abc import Callable
from dataclasses import dataclass, field
from typing import Any

from redsquirrel.agent.tools.base import ToolContext
from redsquirrel.agent.tools.catalog import EDIT, ToolSpec
from redsquirrel.llm.base import CancelToken, ChatMessage, ChatModel, ToolCall
from redsquirrel.logging import get_logger

log = get_logger(__name__)

FINAL_NUDGE = ("Tool budget reached. Answer now from what you have gathered; say plainly "
               "what you could not verify.")


@dataclass(slots=True)
class LoopLimits:
    max_rounds: int = 8          # model turns that may call tools
    max_calls_per_round: int = 6


@dataclass(slots=True)
class LoopResult:
    answer: str
    proposal: dict[str, Any] | None = None
    """The edit tool's full result (id, path, diff) when the run ended in a proposal."""
    rounds: int = 0
    tool_calls: list[dict[str, Any]] = field(default_factory=list)
    usage: list[dict[str, int]] = field(default_factory=list)
    stopped_by_limit: bool = False


def _render(value: Any, limit: int) -> str:
    text = value if isinstance(value, str) else json.dumps(value, default=str, ensure_ascii=False)
    if len(text) > limit:
        text = text[:limit] + f"\n... [truncated {len(text) - limit} characters; narrow the request]"
    return text


def run_tool_loop(model: ChatModel, system: str, history: list[ChatMessage],
                  tools: dict[str, ToolSpec], ctx: ToolContext,
                  limits: LoopLimits | None = None, cancel: CancelToken | None = None,
                  on_event: Callable[[dict[str, Any]], None] | None = None,
                  **options: object) -> LoopResult:
    limits = limits or LoopLimits()
    if hasattr(model, "run_loop"):  # the backend runs the loop; the host still runs the tools
        return _external_loop(model, system, history, tools, ctx, limits, cancel, on_event)
    messages = list(history)
    schemas = [spec.schema() for spec in tools.values()]
    cache: dict[str, tuple[str, bool]] = {}
    result = LoopResult(answer="")
    emit = on_event or (lambda event: None)

    for _ in range(limits.max_rounds):
        if cancel is not None and cancel.cancelled:
            result.answer = "Cancelled."
            return result
        turn = model.chat(messages, schemas, system=system, cancel=cancel, **options)
        result.rounds += 1
        if turn.usage:
            result.usage.append(turn.usage)
        if not turn.tool_calls:
            result.answer = turn.text
            return result

        calls = turn.tool_calls[: limits.max_calls_per_round]
        messages.append(ChatMessage("assistant", turn.text, tool_calls=calls))
        for call in calls:
            text, failed, raw = _execute(call, tools, ctx, cache)
            result.tool_calls.append({"name": call.name, "arguments": call.arguments,
                                      "error": failed})
            emit({"type": "tool", "name": call.name, "error": failed})
            messages.append(ChatMessage("tool", text, tool_call_id=call.id, is_error=failed))
            spec = tools.get(call.name)
            if spec is not None and spec.tier == EDIT and not failed:  # stop: a person decides next
                result.proposal = raw if isinstance(raw, dict) else {"result": raw}
                result.answer = turn.text or "I prepared a change for your review."
                return result

    # Budget spent: one last turn, no tools, so the model has to answer.
    result.stopped_by_limit = True
    messages.append(ChatMessage("user", FINAL_NUDGE))
    final = model.chat(messages, [], system=system, cancel=cancel, **options)
    if final.usage:
        result.usage.append(final.usage)
    result.answer = final.text
    return result


def _execute(call: ToolCall, tools: dict[str, ToolSpec], ctx: ToolContext,
             cache: dict[str, tuple[str, bool, Any]]) -> tuple[str, bool, Any]:
    """Returns (text for the model, failed, raw result)."""
    spec = tools.get(call.name)
    if spec is None:
        return f"unknown tool {call.name!r}; available: {sorted(tools)}", True, None
    key = call.name + json.dumps(call.arguments, sort_keys=True, default=str)
    if spec.tier != EDIT and key in cache:
        return cache[key]
    try:
        raw = spec.fn(ctx, **call.arguments)
        outcome = (_render(raw, spec.max_result_chars), False, raw)
    except TypeError as exc:   # wrong or missing arguments from the model
        outcome = (f"bad arguments for {call.name}: {exc}", True, None)
    except Exception as exc:   # noqa: BLE001 - a failing tool is reported to the model, not raised
        log.info("tool %s failed: %s", call.name, exc)
        outcome = (f"{call.name} failed: {exc}", True, None)
    if spec.tier != EDIT:
        cache[key] = outcome
    return outcome


def _external_loop(model: Any, system: str, history: list[ChatMessage], tools: dict[str, ToolSpec],
                   ctx: ToolContext, limits: LoopLimits, cancel: CancelToken | None,
                   on_event: Callable[[dict[str, Any]], None] | None) -> LoopResult:
    cache: dict[str, tuple[str, bool, Any]] = {}
    result = LoopResult(answer="")
    emit = on_event or (lambda event: None)

    def execute(call: ToolCall) -> tuple[str, bool]:
        if result.proposal is not None:
            return "A proposal is already waiting for the user's review. Stop and summarise it.", True
        text, failed, raw = _execute(call, tools, ctx, cache)
        result.tool_calls.append({"name": call.name, "arguments": call.arguments, "error": failed})
        emit({"type": "tool", "name": call.name, "error": failed})
        spec = tools.get(call.name)
        if spec is not None and spec.tier == EDIT and not failed:
            result.proposal = raw if isinstance(raw, dict) else {"result": raw}
            return "Proposal created and shown to the user for review. Stop now and summarise it.", False
        return text, failed

    turn = model.run_loop(list(history), [spec.schema() for spec in tools.values()], execute,
                          system=system, max_calls=limits.max_rounds * limits.max_calls_per_round,
                          cancel=cancel)
    result.rounds = 1
    result.answer = turn.text or ("I prepared a change for your review." if result.proposal else "")
    return result
