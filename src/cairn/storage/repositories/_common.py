from __future__ import annotations

from datetime import UTC, datetime


def now() -> datetime:
    return datetime.now(UTC)


def to_db(dt: datetime | None) -> str | None:
    return dt.isoformat() if dt else None


def from_db(value: str | None) -> datetime | None:
    return datetime.fromisoformat(value) if value else None
