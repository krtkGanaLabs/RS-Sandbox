"""Anthropic Messages API, standard library only.

Only what is specific to this vendor lives here: headers, the content-block
message format, the stream event names and prompt caching. Everything shared
is in ``_http`` and ``common``.
"""

from __future__ import annotations

import time
from collections.abc import Callable, Iterator
from typing import Any

from redsquirrel.config import ProviderSettings
from redsquirrel.errors import ModelUnavailable
from redsquirrel.llm.base import (
    CancelToken, ChatMessage, Completion, ModelInfo, ModelTurn, ToolCall, ToolSchema,
)
from redsquirrel.llm.providers._http import HttpClient, sse_events
from redsquirrel.llm.providers.common import normalise_usage, replay, require_key
from redsquirrel.llm.tokens import estimate_tokens

_API_VERSION = "2023-06-01"


class AnthropicBackend:
    def __init__(self, settings: ProviderSettings, model: str,
                 tokenize: Callable[[str], list[int]] = estimate_tokens) -> None:
        self.settings = settings
        self.model = model
        self._tokenize = tokenize
        self._http = HttpClient(settings.base_url, settings.timeout_seconds, settings.max_retries)
        self._usage: list[dict[str, int]] = []

    # ------------------------------------------------------------ lifecycle
    def health(self) -> bool:
        require_key(self.settings)
        return True

    def ensure_model(self) -> ModelInfo:
        return ModelInfo(name=self.model, path=f"anthropic:{self.model}", sha256="", size_bytes=0)

    def close(self) -> None:
        """Connections are per request; nothing is held open."""

    def provenance(self) -> dict[str, Any]:
        return {"provider": "anthropic", "model": self.model,
                "temperature": self.settings.temperature,
                "max_tokens": self.settings.max_tokens, "usage": list(self._usage)}

    def tokenize(self, text: str) -> list[int]:
        return self._tokenize(text)

    # ------------------------------------------------------------ inference
    def generate(self, prompt: str, system: str | None = None,
                 cancel: CancelToken | None = None, **options: object) -> Completion:
        started = time.perf_counter_ns()
        if self.settings.fixture_dir:
            text = replay(self.settings, prompt, system)
        else:
            body = self._body(system, [{"role": "user", "content": prompt}], options)
            data = self._http.post_json("/v1/messages", body, self._headers())
            text = "".join(b.get("text", "") for b in data.get("content", []) if b.get("type") == "text")
            self._usage.append(normalise_usage(data.get("usage") or {}))
        return Completion(text=text, prompt_eval_count=len(self._tokenize(prompt)),
                          eval_count=len(self._tokenize(text)),
                          total_duration_ns=time.perf_counter_ns() - started)

    def stream(self, prompt: str, system: str | None = None,
               stats: dict[str, int] | None = None, cancel: CancelToken | None = None,
               **options: object) -> Iterator[str]:
        if self.settings.fixture_dir:
            yield replay(self.settings, prompt, system)
            return
        started = time.perf_counter_ns()
        usage: dict[str, Any] = {}
        body = self._body(system, [{"role": "user", "content": prompt}], options)
        body["stream"] = True
        connection, response = self._http.open("/v1/messages", body, self._headers())
        try:
            for event in sse_events(response):
                if cancel is not None and cancel.cancelled:
                    break
                kind = event.get("type")
                if kind == "message_start":
                    usage.update((event.get("message") or {}).get("usage") or {})
                elif kind == "message_delta":
                    usage.update(event.get("usage") or {})
                elif kind == "error":
                    raise ModelUnavailable(f"stream error: {event.get('error')}")
                elif kind == "content_block_delta":
                    token = (event.get("delta") or {}).get("text", "")
                    if token:
                        yield token
        finally:
            connection.close()
        record = normalise_usage(usage)
        self._usage.append(record)
        if stats is not None:
            stats.update(prompt_eval_count=record["input_tokens"], eval_count=record["output_tokens"],
                         total_duration_ns=time.perf_counter_ns() - started)

    def chat(self, messages: list[ChatMessage], tools: list[ToolSchema],
             system: str | None = None, cancel: CancelToken | None = None,
             **options: object) -> ModelTurn:
        body = self._body(system, to_wire(messages), options)
        if tools:
            wire_tools: list[dict[str, Any]] = [
                {"name": t.name, "description": t.description, "input_schema": t.parameters}
                for t in tools]
            if self.settings.cache_prompt:
                # Marks the end of the stable prefix: system prompt + tool list.
                wire_tools[-1]["cache_control"] = {"type": "ephemeral"}
            body["tools"] = wire_tools
        data = self._http.post_json("/v1/messages", body, self._headers())
        usage = normalise_usage(data.get("usage") or {})
        self._usage.append(usage)
        text, calls = [], []
        for block in data.get("content", []):
            if block.get("type") == "text":
                text.append(block.get("text", ""))
            elif block.get("type") == "tool_use":
                calls.append(ToolCall(block["id"], block["name"], block.get("input") or {}))
        return ModelTurn("".join(text), calls, data.get("stop_reason", ""), usage)

    # ------------------------------------------------------------ internals
    def _headers(self) -> dict[str, str]:
        return {"x-api-key": require_key(self.settings), "anthropic-version": _API_VERSION,
                "content-type": "application/json"}

    def _body(self, system: str | None, messages: list[dict[str, Any]],
              options: dict[str, object]) -> dict[str, Any]:
        body: dict[str, Any] = {
            "model": str(options.get("model", self.model)),
            "max_tokens": int(options.get("max_tokens", self.settings.max_tokens)),
            "temperature": float(options.get("temperature", self.settings.temperature)),
            "messages": messages,
        }
        if system:
            block: dict[str, Any] = {"type": "text", "text": system}
            if self.settings.cache_prompt:
                block["cache_control"] = {"type": "ephemeral"}
            body["system"] = [block]
        return body


def to_wire(messages: list[ChatMessage]) -> list[dict[str, Any]]:
    """Neutral messages to content blocks. Consecutive tool results merge into one
    user turn, as the API requires."""
    wire: list[dict[str, Any]] = []
    for message in messages:
        if message.role == "tool":
            block = {"type": "tool_result", "tool_use_id": message.tool_call_id,
                     "content": message.content, "is_error": message.is_error}
            previous = wire[-1] if wire else None
            if (previous and previous["role"] == "user" and isinstance(previous["content"], list)
                    and previous["content"][0].get("type") == "tool_result"):
                previous["content"].append(block)
            else:
                wire.append({"role": "user", "content": [block]})
        elif message.role == "assistant" and message.tool_calls:
            blocks: list[dict[str, Any]] = []
            if message.content:
                blocks.append({"type": "text", "text": message.content})
            blocks += [{"type": "tool_use", "id": call.id, "name": call.name,
                        "input": call.arguments} for call in message.tool_calls]
            wire.append({"role": "assistant", "content": blocks})
        else:
            wire.append({"role": message.role, "content": message.content})
    return wire
