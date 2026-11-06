"""The parser contract and its registry.

Everything downstream of this module knows only ``ParsedFile``. That is the
single seam that lets libclang replace or supplement tree-sitter later without
touching the graph, retrieval or agent layers.
"""

from __future__ import annotations

from typing import Protocol, runtime_checkable

from redsquirrel.domain.ir import ParsedFile
from redsquirrel.domain.models import Language


@runtime_checkable
class ParserBackend(Protocol):
    name: str
    version: str

    def supports(self, language: Language) -> bool:
        """Whether this backend can parse the given language at all."""
        ...

    def parse(self, rel_path: str, source: bytes, language: Language) -> ParsedFile:
        """Parse one file in isolation.

        Must never raise for malformed input: return a ParsedFile carrying
        diagnostics instead. One bad file in a large tree must not fail the run.
        """
        ...


_REGISTRY: dict[str, type] = {}


def register_parser(name: str, factory: type) -> None:
    _REGISTRY[name] = factory


def get_parser(name: str, **options: object) -> ParserBackend:
    if name not in _REGISTRY:
        available = ", ".join(sorted(_REGISTRY)) or "none registered"
        raise KeyError(f"unknown parser backend {name!r} (available: {available})")
    return _REGISTRY[name](**options)  # type: ignore[no-any-return]
