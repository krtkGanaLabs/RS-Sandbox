"""Backend contract and model-neutral inference result types."""

from __future__ import annotations

import threading
from collections.abc import Callable, Iterator
from dataclasses import dataclass
from typing import Any, Protocol


@dataclass(slots=True, frozen=True)
class ModelInfo:
    name: str
    path: str
    sha256: str
    size_bytes: int


@dataclass(slots=True)
class Completion:
    text: str
    prompt_eval_count: int = 0
    eval_count: int = 0
    total_duration_ns: int = 0

    @property
    def tokens_per_second(self) -> float:
        if not self.total_duration_ns or not self.eval_count:
            return 0.0
        return self.eval_count / (self.total_duration_ns / 1e9)


class CancelToken:
    def __init__(self, check: Callable[[], bool] | None = None) -> None:
        """``check`` lets the host stop a run from its own thread, e.g. a C++ flag."""
        self._cancelled = threading.Event()
        self._check = check

    def cancel(self) -> None:
        self._cancelled.set()

    @property
    def cancelled(self) -> bool:
        if not self._cancelled.is_set() and self._check is not None and self._check():
            self._cancelled.set()
        return self._cancelled.is_set()


class LlmBackend(Protocol):
    def health(self) -> bool: ...

    def ensure_model(self) -> ModelInfo: ...

    def generate(
        self,
        prompt: str,
        system: str | None = None,
        cancel: CancelToken | None = None,
        **options: object,
    ) -> Completion: ...

    def stream(
        self,
        prompt: str,
        system: str | None = None,
        stats: dict[str, int] | None = None,
        cancel: CancelToken | None = None,
        **options: object,
    ) -> Iterator[str]: ...

    def tokenize(self, text: str) -> list[int]: ...

    def provenance(self) -> dict[str, Any]: ...

    def close(self) -> None: ...


# ---------------------------------------------------------------- tool calling
# Vendor-neutral conversation types. A provider adapter translates these to and
# from its own wire format; nothing above ``llm/`` sees a vendor format.

@dataclass(slots=True)
class ToolCall:
    id: str
    name: str
    arguments: dict[str, Any]


@dataclass(slots=True)
class ChatMessage:
    role: str                                  # "user" | "assistant" | "tool"
    content: str = ""
    tool_calls: list[ToolCall] | None = None   # assistant turns that call tools
    tool_call_id: str | None = None            # tool results answer one call
    is_error: bool = False                     # tool result that failed


@dataclass(slots=True)
class ToolSchema:
    """What the model is told about a tool. ``parameters`` is a JSON schema."""
    name: str
    description: str
    parameters: dict[str, Any]


@dataclass(slots=True)
class ModelTurn:
    text: str
    tool_calls: list[ToolCall]
    stop_reason: str = ""                      # provider's own value, for traces
    usage: dict[str, int] | None = None


class ChatModel(Protocol):
    """A model that can be offered tools. ``system`` is kept separate so the
    stable prefix (system prompt + tool list) stays byte-identical across turns
    and providers can cache it."""

    def chat(self, messages: list[ChatMessage], tools: list[ToolSchema],
             system: str | None = None, cancel: CancelToken | None = None,
             **options: object) -> ModelTurn: ...


ToolExecutor = Callable[[ToolCall], "tuple[str, bool]"]
"""Runs one tool call for an external agent loop: (text for the model, failed)."""


class AgentModel(Protocol):
    """A backend that runs the tool loop itself (e.g. an agent SDK). The host still
    executes every tool through ``execute``, so tiers, caps and the approval
    rule for edits apply unchanged."""

    def run_loop(self, messages: list[ChatMessage], tools: list[ToolSchema],
                 execute: ToolExecutor, system: str | None = None, max_calls: int = 30,
                 cancel: CancelToken | None = None) -> ModelTurn: ...
