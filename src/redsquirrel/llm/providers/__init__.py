"""Remote model providers behind the one ``LlmBackend`` contract.

Everything above ``llm/`` talks to ``LlmBackend`` only. A provider is one
module here; adding another (OpenAI, a local server, ...) means adding a module
and a line in ``_PROVIDERS`` - nothing else changes.
"""

from __future__ import annotations

import importlib
from collections.abc import Callable

from redsquirrel.config import ProviderSettings
from redsquirrel.llm.base import LlmBackend
from redsquirrel.llm.tokens import estimate_tokens

# provider name -> (module, class). Imported lazily so an unused provider costs nothing.
_PROVIDERS: dict[str, tuple[str, str]] = {
    "anthropic": ("redsquirrel.llm.providers.anthropic", "AnthropicBackend"),
}


def build_provider(settings: ProviderSettings,
                   tokenize: Callable[[str], list[int]] = estimate_tokens) -> LlmBackend:
    try:
        module_name, class_name = _PROVIDERS[settings.provider]
    except KeyError:
        raise ValueError(f"unknown provider {settings.provider!r}; known: {sorted(_PROVIDERS)}") from None
    backend = getattr(importlib.import_module(module_name), class_name)
    return backend(settings, tokenize)
