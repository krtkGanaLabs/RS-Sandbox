"""Provider backends without network: request shape, streaming, usage accounting."""

from __future__ import annotations

import json

from redsquirrel.config import ProviderSettings
from redsquirrel.llm.providers import build_provider
from redsquirrel.llm.providers.anthropic import AnthropicBackend


class _Response:
    def __init__(self, events: list[dict]) -> None:
        self._events = events

    def __iter__(self):
        for event in self._events:
            yield ("data: " + json.dumps(event) + "\n").encode()


class _Connection:
    def close(self) -> None:
        pass


def test_request_body_uses_profile_model_and_caches_system_prompt() -> None:
    settings = ProviderSettings()
    body = AnthropicBackend(settings)._body("question", "system", True,
                                      {"model": settings.profiles.classify})
    assert body["model"] == settings.profiles.classify
    assert body["system"][0]["cache_control"] == {"type": "ephemeral"}
    assert body["stream"] is True


def test_stream_yields_text_and_records_usage() -> None:
    backend = AnthropicBackend(ProviderSettings())
    events = [
        {"type": "message_start", "message": {"usage": {"input_tokens": 12,
                                                         "cache_read_input_tokens": 8}}},
        {"type": "content_block_delta", "delta": {"text": "Hel"}},
        {"type": "content_block_delta", "delta": {"text": "lo"}},
        {"type": "message_delta", "usage": {"output_tokens": 2}},
    ]
    backend._open = lambda body: (_Connection(), _Response(events))
    stats: dict[str, int] = {}
    assert "".join(backend.stream("q", "s", stats=stats)) == "Hello"
    assert stats["prompt_eval_count"] == 12 and stats["eval_count"] == 2
    assert backend.provenance()["usage"][-1]["cache_read_input_tokens"] == 8


def test_build_provider_selects_by_name() -> None:
    assert isinstance(build_provider(ProviderSettings(provider="anthropic")), AnthropicBackend)
