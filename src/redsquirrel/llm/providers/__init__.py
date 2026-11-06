"""Model servers behind the vendor-neutral ``LlmBackend`` / ``ChatModel`` contracts.

A provider entry in config names a wire protocol (``kind``) and where to reach
it; a model profile names ``provider:model`` per kind of task. Adding a vendor
means one module and one line in ``_KINDS`` - nothing above ``llm/`` changes.
"""

from __future__ import annotations

import importlib
from collections.abc import Callable
from typing import Any

from redsquirrel.config import ModelProfiles, ProviderSettings
from redsquirrel.llm.tokens import estimate_tokens

# kind -> (module, class). Imported lazily so an unused kind costs nothing.
_KINDS: dict[str, tuple[str, str]] = {
    "anthropic": ("redsquirrel.llm.providers.anthropic", "AnthropicBackend"),
    "chat_completions": ("redsquirrel.llm.providers.chat_completions", "ChatCompletionsBackend"),
    "copilot": ("redsquirrel.llm.providers.copilot", "CopilotBackend"),   # optional extra
}


def build_backend(settings: ProviderSettings, model: str,
                  tokenize: Callable[[str], list[int]] = estimate_tokens) -> Any:
    try:
        module_name, class_name = _KINDS[settings.kind]
    except KeyError:
        raise ValueError(f"unknown provider kind {settings.kind!r}; known: {sorted(_KINDS)}") from None
    return getattr(importlib.import_module(module_name), class_name)(settings, model, tokenize)


class ModelRouter:
    """Resolves a task profile (``answer``, ``logs``, ...) to a backend, one per
    provider:model pair, created on first use."""

    def __init__(self, providers: dict[str, ProviderSettings], profiles: ModelProfiles) -> None:
        self.providers = providers
        self.profiles = profiles
        self._backends: dict[str, Any] = {}

    def resolve(self, profile: str) -> Any:
        target = getattr(self.profiles, profile, None)
        if not target or ":" not in target:
            raise ValueError(f"model profile {profile!r} must be 'provider:model', got {target!r}")
        provider, model = target.split(":", 1)
        if provider not in self.providers:
            raise ValueError(f"profile {profile!r} names unknown provider {provider!r}; "
                             f"configured: {sorted(self.providers)}")
        if target not in self._backends:
            self._backends[target] = build_backend(self.providers[provider], model)
        return self._backends[target]

    def close(self) -> None:
        for backend in self._backends.values():
            backend.close()
