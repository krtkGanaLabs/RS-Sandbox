from __future__ import annotations

import json
from typing import Any

from redsquirrel.storage.engine import Database


class ConfigDao:
    """Runtime-mutable settings the UI can change without editing a file.

    Distinct from ``redsquirrel.config.Settings``, which is startup configuration.
    """

    def __init__(self, db: Database) -> None:
        self.db = db

    def get(self, key: str, default: Any = None) -> Any:
        row = self.db.connection.execute(
            "SELECT value FROM app_config WHERE key=?", (key,)
        ).fetchone()
        return json.loads(row["value"]) if row else default

    def set(self, key: str, value: Any) -> None:
        self.db.connection.execute(
            "INSERT INTO app_config(key, value) VALUES (?,?) "
            "ON CONFLICT(key) DO UPDATE SET value=excluded.value",
            (key, json.dumps(value)),
        )

    def all(self) -> dict[str, Any]:
        return {
            r["key"]: json.loads(r["value"])
            for r in self.db.connection.execute("SELECT key, value FROM app_config")
        }
