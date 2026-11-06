"""Provider adapters without network: wire format, tool calls, usage, routing."""

from __future__ import annotations

import json

import pytest

from redsquirrel.config import ModelProfiles, ProviderSettings, Settings
from redsquirrel.llm.base import ChatMessage, ToolCall, ToolSchema
from redsquirrel.llm.providers import ModelRouter
from redsquirrel.llm.providers.anthropic import AnthropicBackend
from redsquirrel.llm.providers.anthropic import to_wire as anthropic_wire
from redsquirrel.llm.providers.chat_completions import ChatCompletionsBackend

TOOL = ToolSchema("find_symbol", "Exact lookup.", {"type": "object", "properties": {}})
HISTORY = [
    ChatMessage("user", "where is Foo?"),
    ChatMessage("assistant", "", tool_calls=[ToolCall("c1", "find_symbol", {"name": "Foo"}),
                                             ToolCall("c2", "find_symbol", {"name": "Bar"})]),
    ChatMessage("tool", "foo.cpp:3", tool_call_id="c1"),
    ChatMessage("tool", "not found", tool_call_id="c2", is_error=True),
]


def test_anthropic_merges_tool_results_into_one_user_turn() -> None:
    wire = anthropic_wire(HISTORY)
    assert [m["role"] for m in wire] == ["user", "assistant", "user"]
    assert [b["tool_use_id"] for b in wire[2]["content"]] == ["c1", "c2"]
    assert wire[2]["content"][1]["is_error"] is True


def test_anthropic_chat_parses_tool_use_and_caches_prefix() -> None:
    backend = AnthropicBackend(ProviderSettings(api_key_env=""), "model-a")
    sent = {}

    def post(path, body, headers):
        sent.update(body)
        return {"content": [{"type": "tool_use", "id": "t1", "name": "find_symbol",
                             "input": {"name": "Foo"}}],
                "stop_reason": "tool_use", "usage": {"input_tokens": 10, "output_tokens": 3}}

    backend._http.post_json = post
    turn = backend.chat(HISTORY[:1], [TOOL], system="sys")
    assert turn.tool_calls[0].arguments == {"name": "Foo"}
    assert sent["tools"][-1]["cache_control"] == {"type": "ephemeral"}
    assert sent["system"][0]["cache_control"] == {"type": "ephemeral"}


def test_chat_completions_round_trips_tool_calls() -> None:
    backend = ChatCompletionsBackend(ProviderSettings(kind="chat_completions", api_key_env=""), "m")
    sent = {}

    def post(path, body, headers):
        sent.update(body)
        return {"choices": [{"finish_reason": "tool_calls", "message": {"content": None,
                "tool_calls": [{"id": "x", "function": {"name": "find_symbol",
                                                         "arguments": "{\"name\": \"Foo\"}"}}]}}],
                "usage": {"prompt_tokens": 7, "completion_tokens": 2}}

    backend._http.post_json = post
    turn = backend.chat(HISTORY, [TOOL], system="sys")
    assert sent["messages"][0] == {"role": "system", "content": "sys"}
    assert json.loads(sent["messages"][2]["tool_calls"][0]["function"]["arguments"]) == {"name": "Foo"}
    assert sent["messages"][3]["role"] == "tool"
    assert turn.tool_calls[0].name == "find_symbol" and turn.usage["input_tokens"] == 7


def test_router_resolves_profiles_and_partial_provider_config() -> None:
    settings = Settings.load(env={
        "REDSQUIRREL_PROVIDERS__LOCAL__BASE_URL": "http://gpu-box:8080/v1",
        "REDSQUIRREL_MODELS__LOGS": "local:devstral-small",
    })
    assert settings.providers["local"].kind == "chat_completions"   # default kept
    assert "anthropic" in settings.providers
    router = ModelRouter(settings.providers, settings.models)
    logs = router.resolve("logs")
    assert isinstance(logs, ChatCompletionsBackend) and logs.model == "devstral-small"
    assert isinstance(router.resolve("answer"), AnthropicBackend)
    with pytest.raises(ValueError):
        ModelRouter(settings.providers, ModelProfiles(answer="nowhere:x")).resolve("answer")
