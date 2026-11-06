"""Model-independent token estimate for budgeting a prompt before it is sent.

Every provider tokenizes differently, so nothing above ``llm/`` may depend on
one tokenizer. Exact counts come back from the provider after the call and are
recorded in the backend's ``provenance()``.
"""

from __future__ import annotations


def estimate_tokens(text: str) -> list[int]:
    """~4 characters per token, shaped like a tokenizer (only the length is used)."""
    return [0] * max(1, (len(text) + 3) // 4)
