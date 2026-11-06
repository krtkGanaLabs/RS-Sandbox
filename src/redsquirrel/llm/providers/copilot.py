"""GitHub Copilot through the official Copilot SDK (optional: ``pip install .[copilot]``).

Unlike the other providers, the SDK runs the agent loop itself (it drives the
Copilot CLI as a local process). So this adapter implements ``run_loop``: our
tools are registered with the SDK, but every call is executed by the host
through ``execute`` - tiers, result caps, the per-run cache and "edits only
become proposals" all still apply.

Locked down on purpose:
* every permission request is rejected. Our own tools skip the permission
  step, so anything that reaches the handler is one of Copilot's built-in tools
  (shell, file edits, ...) and must not run - otherwise an edit could bypass
  the approval step;
* our tools are prefixed ``rs_`` so they cannot collide with built-in names.

Written against the SDK's documented API (define_tool, create_session,
session.on/send, permission decisions). Items marked VERIFY are the spots to
check on first real use; the adapter cannot be tested without an account.
"""

from __future__ import annotations

import asyncio
import importlib.util
import time
from collections.abc import Callable, Iterator
from typing import Any

from redsquirrel.config import ProviderSettings
from redsquirrel.errors import ModelUnavailable
from redsquirrel.llm.base import (
    CancelToken, ChatMessage, Completion, ModelInfo, ModelTurn, ToolCall, ToolExecutor, ToolSchema,
)
from redsquirrel.llm.tokens import estimate_tokens
from redsquirrel.logging import get_logger

log = get_logger(__name__)

PREFIX = "rs_"
_JSON_TYPES = {"string": str, "integer": int, "number": float, "boolean": bool}


def available() -> bool:
    return importlib.util.find_spec("copilot") is not None


class CopilotBackend:
    def __init__(self, settings: ProviderSettings, model: str,
                 tokenize: Callable[[str], list[int]] = estimate_tokens) -> None:
        self.settings = settings
        self.model = model
        self._tokenize = tokenize
        self._calls = 0

    # ------------------------------------------------------------ LlmBackend
    def health(self) -> bool:
        if not available():
            raise ModelUnavailable("Copilot support is not installed (pip install .[copilot])")
        return True

    def ensure_model(self) -> ModelInfo:
        return ModelInfo(name=self.model, path=f"copilot:{self.model}", sha256="", size_bytes=0)

    def close(self) -> None:
        """A client is started and stopped per run."""

    def provenance(self) -> dict[str, Any]:
        # The SDK reports no token usage here; runs count against the Copilot
        # premium-request quota instead.
        return {"provider": "copilot", "model": self.model, "runs": self._calls}

    def tokenize(self, text: str) -> list[int]:
        return self._tokenize(text)

    def generate(self, prompt: str, system: str | None = None,
                 cancel: CancelToken | None = None, **options: object) -> Completion:
        started = time.perf_counter_ns()
        turn = self.run_loop([ChatMessage("user", prompt)], [], lambda call: ("", True), system=system)
        return Completion(text=turn.text, prompt_eval_count=len(self._tokenize(prompt)),
                          eval_count=len(self._tokenize(turn.text)),
                          total_duration_ns=time.perf_counter_ns() - started)

    def stream(self, prompt: str, system: str | None = None,
               stats: dict[str, int] | None = None, cancel: CancelToken | None = None,
               **options: object) -> Iterator[str]:
        yield self.generate(prompt, system, cancel).text

    # ------------------------------------------------------------ AgentModel
    def run_loop(self, messages: list[ChatMessage], tools: list[ToolSchema],
                 execute: ToolExecutor, system: str | None = None, max_calls: int = 30,
                 cancel: CancelToken | None = None) -> ModelTurn:
        self.health()
        self._calls += 1
        return asyncio.run(self._run(_prompt(system, messages), tools, execute, max_calls, cancel))

    async def _run(self, prompt: str, tools: list[ToolSchema], execute: ToolExecutor,
                   max_calls: int, cancel: CancelToken | None) -> ModelTurn:
        from copilot import CopilotClient
        from copilot.rpc import PermissionDecisionReject
        from copilot.session_events import AssistantMessageData, SessionIdleData

        calls: list[ToolCall] = []

        def on_permission(request: Any, invocation: dict) -> Any:
            log.warning("blocked a Copilot built-in tool request: %s", type(request).__name__)
            return PermissionDecisionReject(
                feedback="Only the rs_ tools are available here. Do not use shell or file tools.")

        sdk_tools = [_sdk_tool(schema, execute, calls, max_calls) for schema in tools]
        replies: list[str] = []
        idle = asyncio.Event()

        def on_event(event: Any) -> None:
            data = getattr(event, "data", None)
            if isinstance(data, AssistantMessageData):
                replies.append(getattr(data, "content", "") or "")
            elif isinstance(data, SessionIdleData):
                idle.set()

        async with CopilotClient() as client:
            session = await client.create_session(on_permission_request=on_permission,
                                                  model=self.model, tools=sdk_tools)
            session.on(on_event)
            await session.send(prompt)
            while not idle.is_set():
                if cancel is not None and cancel.cancelled:
                    break
                try:
                    await asyncio.wait_for(idle.wait(), timeout=0.5)
                except asyncio.TimeoutError:
                    pass
            await session.disconnect()
        # The last assistant message is the answer; earlier ones narrate tool use.
        return ModelTurn(replies[-1] if replies else "", calls, "idle", None)


def _prompt(system: str | None, messages: list[ChatMessage]) -> str:
    """The SDK takes one prompt per send, so the conversation is flattened.
    VERIFY: SystemMessageConfig could carry ``system`` separately once its
    fields are documented."""
    parts = [f"Instructions:\n{system}"] if system else []
    for message in messages:
        if message.role in ("user", "assistant") and message.content:
            parts.append(f"{message.role.title()}: {message.content}")
    parts.append(f"Use only the tools whose names start with {PREFIX}.")
    return "\n\n".join(parts)


def _sdk_tool(schema: ToolSchema, execute: ToolExecutor, calls: list[ToolCall], max_calls: int) -> Any:
    """Wrap one of our tools for the SDK: a pydantic model built from our JSON
    schema, and a handler that routes the call back to the host."""
    from copilot import define_tool
    from pydantic import Field, create_model  # installed with the SDK

    properties = schema.parameters.get("properties", {})
    required = set(schema.parameters.get("required", []))
    fields = {
        name: ((_JSON_TYPES.get(spec.get("type"), str)) if name in required
               else (_JSON_TYPES.get(spec.get("type"), str) | None),
               Field(... if name in required else None, description=spec.get("description", "")))
        for name, spec in properties.items()
    }
    params_model = create_model(f"{schema.name}_params", **fields)

    async def handler(params: params_model) -> str:  # type: ignore[valid-type]
        if len(calls) >= max_calls:
            return "Tool budget reached. Answer now from what you have."
        arguments = {key: value for key, value in params.model_dump().items() if value is not None}
        call = ToolCall(f"copilot-{len(calls)}", schema.name, arguments)
        calls.append(call)
        text, _failed = execute(call)
        return text

    handler.__name__ = PREFIX + schema.name
    # VERIFY: our tools skip the permission prompt; built-ins still go through
    # on_permission and are rejected there.
    return define_tool(description=schema.description, skip_permission=True)(handler)
