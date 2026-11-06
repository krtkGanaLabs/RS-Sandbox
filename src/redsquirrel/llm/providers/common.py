"""Pieces every provider shares: usage records and offline fixture replay."""

from __future__ import annotations

import hashlib
import os
from pathlib import Path
from typing import Any

from redsquirrel.config import ProviderSettings
from redsquirrel.errors import ModelUnavailable

USAGE_KEYS = ("input_tokens", "output_tokens", "cache_creation_input_tokens",
              "cache_read_input_tokens")


def require_key(settings: ProviderSettings) -> str:
    if not settings.api_key_env:
        return ""
    key = os.environ.get(settings.api_key_env, "")
    if not key and not settings.fixture_dir:
        raise ModelUnavailable(f"{settings.api_key_env} is not set. Each user sets their own key; "
                               "it is never stored in config or in a workspace.")
    return key


def replay(settings: ProviderSettings, prompt: str, system: str | None) -> str:
    """Deterministic offline responses keyed by prompt hash: tests and evals run
    with no key, no network and no cost."""
    digest = hashlib.sha256(((system or "") + prompt).encode("utf-8")).hexdigest()[:16]
    path = Path(settings.fixture_dir or ".") / f"{digest}.txt"
    if not path.is_file():
        raise ModelUnavailable(f"no fixture for this prompt at {path}")
    return path.read_text(encoding="utf-8")


def normalise_usage(usage: dict[str, Any]) -> dict[str, int]:
    """One usage shape for every provider (``prompt_tokens`` -> ``input_tokens``)."""
    aliases = {"prompt_tokens": "input_tokens", "completion_tokens": "output_tokens"}
    flat = {aliases.get(key, key): value for key, value in usage.items()}
    return {key: int(flat.get(key) or 0) for key in USAGE_KEYS}
