"""The ``/chat/completions`` wire protocol, standard library only.

Not tied to any vendor: llama.cpp server, vLLM, LM Studio, Ollama, Azure and
many hosted services speak it, with whatever model they serve. This is the
default way to reach a local GPU box running an open model.
"""

from __future__ import annotations

import json
import time
from collections.abc import Callable, Iterator
from typing import Any

from redsquirrel.config import ProviderSettings
from redsquirrel.llm.base import (
    CancelToken, ChatMessage, Completion, ModelInfo, ModelTurn, ToolCall, ToolSchema,
)
from redsquirrel.llm.providers._http import HttpClient, sse_events
from redsquirrel.llm.providers.common import normalise_usage, replay, require_key
from redsquirrel.llm.tokens import estimate_tokens


class ChatCompletionsBackend:
    def __init__(self, settings: ProviderSettings, model: str,
                 tokenize: Callable[[str], list[int]] = estimate_tokens) -> None:
        self.settings = settings
        self.model = model
        self._tokenize = tokenize
        self._http = HttpClient(settings.base_url, settings.timeout_seconds, settings.max_retries)
        self._usage: list[dict[str, int]] = []

    def health(self) -> bool:
        require_key(self.settings)
        return True

    def ensure_model(self) -> ModelInfo:
        return ModelInfo(name=self.model, path=f"{self.settings.base_url}:{self.model}",
                         sha256="", size_bytes=0)

    def close(self) -> None:
        """Connections are per request; nothing is held open."""

    def provenance(self) -> dict[str, Any]:
        return {"provider": "chat_completions", "base_url": self.settings.base_url,
                "model": self.model, "temperature": self.settings.temperature,
                "max_tokens": self.settings.max_tokens, "usage": list(self._usage)}

    def tokenize(self, text: str) -> list[int]:
        return self._tokenize(text)

    def generate(self, prompt: str, system: str | None = None,
                 cancel: CancelToken | None = None, **options: object) -> Completion:
        started = time.perf_counter_ns()
        if self.settings.fixture_dir:
            text = replay(self.settings, prompt, system)
        else:
            turn = self.chat([ChatMessage("user", prompt)], [], system=system, **options)
            text = turn.text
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
        body = self._body(to_wire([ChatMessage("user", prompt)], system), options)
        body["stream"] = True
        body["stream_options"] = {"include_usage": True}
        usage: dict[str, Any] = {}
        connection, response = self._http.open("/chat/completions", body, self._headers())
        try:
            for event in sse_events(response):
                if cancel is not None and cancel.cancelled:
                    break
                usage.update(event.get("usage") or {})
                for choice in event.get("choices") or []:
                    token = (choice.get("delta") or {}).get("content") or ""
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
        body = self._body(to_wire(messages, system), options)
        if tools:
            body["tools"] = [{"type": "function", "function": {
                "name": t.name, "description": t.description, "parameters": t.parameters}}
                for t in tools]
        data = self._http.post_json("/chat/completions", body, self._headers())
        usage = normalise_usage(data.get("usage") or {})
        self._usage.append(usage)
        choice = (data.get("choices") or [{}])[0]
        message = choice.get("message") or {}
        calls = []
        for call in message.get("tool_calls") or []:
            function = call.get("function") or {}
            try:
                arguments = json.loads(function.get("arguments") or "{}")
            except json.JSONDecodeError:
                arguments = {"_unparsed": function.get("arguments", "")}
            calls.append(ToolCall(call.get("id", ""), function.get("name", ""), arguments))
        return ModelTurn(message.get("content") or "", calls, choice.get("finish_reason", ""), usage)

    def _headers(self) -> dict[str, str]:
        headers = {"content-type": "application/json"}
        key = require_key(self.settings)
        if key:
            headers["authorization"] = f"Bearer {key}"
        return headers

    def _body(self, messages: list[dict[str, Any]], options: dict[str, object]) -> dict[str, Any]:
        return {"model": str(options.get("model", self.model)),
                "max_tokens": int(options.get("max_tokens", self.settings.max_tokens)),
                "temperature": float(options.get("temperature", self.settings.temperature)),
                "messages": messages}


def to_wire(messages: list[ChatMessage], system: str | None) -> list[dict[str, Any]]:
    wire: list[dict[str, Any]] = [{"role": "system", "content": system}] if system else []
    for message in messages:
        if message.role == "tool":
            wire.append({"role": "tool", "tool_call_id": message.tool_call_id,
                         "content": message.content})
        elif message.role == "assistant" and message.tool_calls:
            wire.append({"role": "assistant", "content": message.content or None,
                         "tool_calls": [{"id": c.id, "type": "function", "function": {
                             "name": c.name, "arguments": json.dumps(c.arguments)}}
                             for c in message.tool_calls]})
        else:
            wire.append({"role": message.role, "content": message.content})
    return wire
