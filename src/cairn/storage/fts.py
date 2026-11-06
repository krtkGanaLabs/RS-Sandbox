"""Shared FTS5 query normalization for storage-backed searches."""

from __future__ import annotations

import re

_FTS_SPECIAL = re.compile(r'["\*\(\)\:\^]')


def query_tokens(raw: str) -> list[str]:
    return [
        token.lower()
        for token in re.split(r"[^A-Za-z0-9_]+", _FTS_SPECIAL.sub(" ", raw))
        if len(token) > 2
    ][:12]


def to_fts_query(raw: str) -> str:
    tokens = query_tokens(raw)
    return " OR ".join(f'"{token}"*' for token in tokens)
