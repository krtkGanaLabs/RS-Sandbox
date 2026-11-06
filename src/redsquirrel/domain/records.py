"""Plain typed records, standard library only.

A record is a keyword-only dataclass that, like the pydantic models it
replaces, ignores unknown keys and builds nested records from dicts. That is
all this code base used pydantic for, and it avoids a compiled dependency
that has to match the embedding application's Python exactly.
"""

from __future__ import annotations

import dataclasses
import types
import typing
from pathlib import Path
from typing import Any, get_args, get_origin

_TRUE = {"1", "true", "yes", "on"}
_FALSE = {"0", "false", "no", "off"}


def _convert(value: Any, hint: Any) -> Any:
    if value is None:
        return None
    origin = get_origin(hint)
    if origin in (typing.Union, types.UnionType):
        for arg in get_args(hint):
            if arg is type(None):
                continue
            try:
                return _convert(value, arg)
            except (TypeError, ValueError):
                continue
        return value
    if origin is list and isinstance(value, list):
        item_hint = (get_args(hint) or (Any,))[0]
        return [_convert(item, item_hint) for item in value]
    if origin is dict and isinstance(value, dict):
        value_hint = (get_args(hint) or (Any, Any))[1]
        return {key: _convert(item, value_hint) for key, item in value.items()}
    if dataclasses.is_dataclass(hint) and isinstance(value, dict):
        return hint(**value)
    if isinstance(value, str):
        if hint is Path:
            return Path(value)
        if hint is bool:
            lowered = value.strip().lower()
            if lowered in _TRUE:
                return True
            if lowered in _FALSE:
                return False
            raise ValueError(f"not a boolean: {value!r}")
        if hint in (int, float):
            return hint(value)
    return value


def record(cls: type) -> type:
    """Make ``cls`` a keyword-only dataclass that drops unknown keys."""
    cls = dataclasses.dataclass(kw_only=True)(cls)
    generated_init = cls.__init__
    names = {f.name for f in dataclasses.fields(cls)}
    hints: dict[str, Any] = {}

    def __init__(self, **kwargs: Any) -> None:
        if not hints:
            hints.update(typing.get_type_hints(cls))
        kept = {key: _convert(value, hints[key]) for key, value in kwargs.items() if key in names}
        generated_init(self, **kept)

    cls.__init__ = __init__
    return cls


def check_range(owner: str, name: str, value: float, low: float | None = None,
                high: float | None = None) -> None:
    if (low is not None and value < low) or (high is not None and value > high):
        raise ValueError(f"{owner}.{name}={value} is outside [{low}, {high}]")


def to_plain(item: Any) -> Any:
    """``json.dumps`` default hook: records become dicts, paths become strings."""
    if dataclasses.is_dataclass(item) and not isinstance(item, type):
        return dataclasses.asdict(item)
    if isinstance(item, Path):
        return str(item)
    raise TypeError(f"{type(item).__name__} is not JSON serializable")
