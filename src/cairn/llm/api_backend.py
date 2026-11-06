"""Claude over HTTPS, standard library only.

No SDK and no HTTP package: one documented REST call is easier to audit than a
dependency tree. This module is the only place in the package allowed to open
a network connection (enforced by ``tests/test_layering.py``).

Implements the same ``LlmBackend`` contract as the local backend, so nothing
above this layer changes when the backend is switched.
"""

from __future__ import annotations

import hashlib
import http.client
import json
import os
import ssl
import time
from collections.abc import Callable, Iterator
from pathlib import Path
from typing import Any
from urllib.parse import urlsplit

from cairn.config import ApiSettings
from cairn.errors import ModelUnavailable
from cairn.llm.base import CancelToken, Completion, ModelInfo
from cairn.logging import get_logger

log = get_logger(__name__)

_API_VERSION = "2023-06-01"
_RETRY_STATUSES = {429, 500, 502, 503, 504, 529}


def estimate_tokens(text: str) -> list[int]:
    """Approximate count (~4 characters per token), shaped like a tokenizer.

    Only the length is ever used. The exact numbers come back from the API in
    ``usage`` and are recorded in ``provenance()``; this is for budgeting a
    prompt before it is sent.
    """
    return [0] * max(1, (len(text) + 3) // 4)


class ApiBackend:
    def __init__(self, settings: ApiSettings,
                 tokenize: Callable[[str], list[int]] = estimate_tokens) -> None:
        self.settings = settings
        self._tokenize = tokenize
        self._usage: list[dict[str, int]] = []

    # ------------------------------------------------------------ lifecycle
    def health(self) -> bool:
        if self.settings.fixture_dir:
            return True
        if not os.environ.get(self.settings.api_key_env):
            raise ModelUnavailable(
                f"{self.settings.api_key_env} is not set. Each user sets their own key; "
                "it is never stored in config or in a workspace."
            )
        return True

    def ensure_model(self) -> ModelInfo:
        """There is no file to verify, so identity is the pinned model name."""
        return ModelInfo(name=self.settings.model, path=f"anthropic:{self.settings.model}",
                         sha256="", size_bytes=0)

    def close(self) -> None:
        """Connections are per request; nothing is held open."""

    def provenance(self) -> dict[str, Any]:
        return {
            "provider": "anthropic",
            "model": self.settings.model,
            "temperature": self.settings.temperature,
            "max_tokens": self.settings.max_tokens,
            "usage": list(self._usage),
        }

    def tokenize(self, text: str) -> list[int]:
        return self._tokenize(text)

    # ------------------------------------------------------------ inference
    def generate(self, prompt: str, system: str | None = None,
                 cancel: CancelToken | None = None, **options: object) -> Completion:
        started = time.perf_counter_ns()
        if self.settings.fixture_dir:
            text = self._replay(prompt, system)
        else:
            data = self._call(self._body(prompt, system, stream=False, options=options))
            text = "".join(block.get("text", "") for block in data.get("content", [])
                           if block.get("type") == "text")
            self._record_usage(data.get("usage") or {})
        return Completion(text=text, prompt_eval_count=len(self._tokenize(prompt)),
                          eval_count=len(self._tokenize(text)),
                          total_duration_ns=time.perf_counter_ns() - started)

    def stream(self, prompt: str, system: str | None = None,
               stats: dict[str, int] | None = None, cancel: CancelToken | None = None,
               **options: object) -> Iterator[str]:
        if self.settings.fixture_dir:
            yield self._replay(prompt, system)
            return
        started = time.perf_counter_ns()
        parts: list[str] = []
        usage: dict[str, Any] = {}
        connection, response = self._open(self._body(prompt, system, stream=True, options=options))
        try:
            for raw in response:
                if cancel is not None and cancel.cancelled:
                    break
                line = raw.decode("utf-8", "replace").strip()
                if not line.startswith("data:"):
                    continue
                event = json.loads(line[5:].strip() or "{}")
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
                        parts.append(token)
                        yield token
        finally:
            connection.close()
        self._record_usage(usage)
        if stats is not None:
            stats.update(prompt_eval_count=int(usage.get("input_tokens", 0)),
                         eval_count=int(usage.get("output_tokens", 0)),
                         total_duration_ns=time.perf_counter_ns() - started)

    # ------------------------------------------------------------ internals
    def _body(self, prompt: str, system: str | None, stream: bool,
              options: dict[str, object]) -> dict[str, Any]:
        body: dict[str, Any] = {
            "model": str(options.get("model", self.settings.model)),
            "max_tokens": int(options.get("max_tokens", self.settings.max_tokens)),
            "temperature": float(options.get("temperature", self.settings.temperature)),
            "messages": [{"role": "user", "content": prompt}],
        }
        if system:
            block: dict[str, Any] = {"type": "text", "text": system}
            if self.settings.cache_system_prompt:
                # The system prompt is identical across questions, so caching it
                # is the cheapest saving available.
                block["cache_control"] = {"type": "ephemeral"}
            body["system"] = [block]
        if stream:
            body["stream"] = True
        return body

    def _connection(self) -> http.client.HTTPSConnection:
        target = urlsplit(self.settings.base_url)
        context = ssl.create_default_context()
        proxy = (os.environ.get("HTTPS_PROXY") or os.environ.get("https_proxy") or "").strip()
        timeout = self.settings.timeout_seconds
        if proxy:
            via = urlsplit(proxy if "://" in proxy else f"http://{proxy}")
            connection = http.client.HTTPSConnection(via.hostname, via.port or 8080,
                                                     timeout=timeout, context=context)
            connection.set_tunnel(target.hostname, target.port or 443)
            return connection
        return http.client.HTTPSConnection(target.hostname, target.port or 443,
                                           timeout=timeout, context=context)

    def _headers(self) -> dict[str, str]:
        return {
            "x-api-key": os.environ.get(self.settings.api_key_env, ""),
            "anthropic-version": _API_VERSION,
            "content-type": "application/json",
        }

    def _open(self, body: dict[str, Any]) -> tuple[http.client.HTTPSConnection, http.client.HTTPResponse]:
        """POST with bounded retries on overload and rate limits."""
        payload = json.dumps(body).encode("utf-8")
        delay = 1.0
        for attempt in range(self.settings.max_retries + 1):
            connection = self._connection()
            try:
                connection.request("POST", "/v1/messages", body=payload, headers=self._headers())
                response = connection.getresponse()
            except OSError as exc:
                connection.close()
                if attempt == self.settings.max_retries:
                    raise ModelUnavailable(f"cannot reach {self.settings.base_url}: {exc}") from exc
            else:
                if response.status < 400:
                    return connection, response
                detail = response.read(400).decode("utf-8", "replace")
                connection.close()
                if response.status not in _RETRY_STATUSES or attempt == self.settings.max_retries:
                    raise ModelUnavailable(f"{response.status}: {detail}")
                log.warning("API returned %s, retrying in %.0fs", response.status, delay)
            time.sleep(delay)
            delay = min(delay * 2, 16.0)
        raise ModelUnavailable("unreachable")  # loop always returns or raises

    def _call(self, body: dict[str, Any]) -> dict[str, Any]:
        connection, response = self._open(body)
        try:
            return json.loads(response.read().decode("utf-8"))
        finally:
            connection.close()

    def _record_usage(self, usage: dict[str, Any]) -> None:
        keys = ("input_tokens", "output_tokens",
                "cache_creation_input_tokens", "cache_read_input_tokens")
        self._usage.append({key: int(usage.get(key) or 0) for key in keys})

    def _replay(self, prompt: str, system: str | None) -> str:
        """Deterministic offline responses keyed by prompt hash: tests and evals
        run with no key, no network and no cost."""
        directory = Path(self.settings.fixture_dir or ".")
        digest = hashlib.sha256(((system or "") + prompt).encode("utf-8")).hexdigest()[:16]
        path = directory / f"{digest}.txt"
        if not path.is_file():
            raise ModelUnavailable(f"no fixture for this prompt at {path}")
        return path.read_text(encoding="utf-8")
