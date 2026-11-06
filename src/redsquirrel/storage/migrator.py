"""Forward-only SQL migrations applied from ``storage/migrations/*.sql``.

Files are named ``NNNN_description.sql`` and applied in lexical order inside one
transaction each. No down-migrations: V1 recovers by deleting the DB and
re-indexing, which is cheap and honest.
"""

from __future__ import annotations

from importlib import resources

from redsquirrel.logging import get_logger
from redsquirrel.storage.engine import Database

log = get_logger(__name__)

_TRACKING_TABLE = """
CREATE TABLE IF NOT EXISTS schema_migrations (
    name       TEXT PRIMARY KEY,
    applied_at TEXT NOT NULL DEFAULT (datetime('now'))
)
"""


def _migration_files() -> list[tuple[str, str]]:
    pkg = resources.files("redsquirrel.storage.migrations")
    out: list[tuple[str, str]] = []
    for entry in sorted(p.name for p in pkg.iterdir() if p.name.endswith(".sql")):
        out.append((entry, (pkg / entry).read_text(encoding="utf-8")))
    return out


def migrate(db: Database) -> list[str]:
    """Apply pending migrations. Returns the names applied."""
    conn = db.connection
    conn.executescript(_TRACKING_TABLE)
    applied = {r["name"] for r in conn.execute("SELECT name FROM schema_migrations")}
    newly: list[str] = []
    for name, sql in _migration_files():
        if name in applied:
            continue
        log.info("applying migration %s", name)
        # executescript() implicitly commits any open transaction, so the
        # BEGIN/COMMIT must live inside the script text rather than around it.
        # Migrations therefore must not contain PRAGMA statements that are
        # no-ops inside a transaction - connection pragmas live in engine.py.
        script = (
            "BEGIN;\n"
            f"{sql}\n"
            f"INSERT INTO schema_migrations(name) VALUES ('{name}');\n"
            "COMMIT;"
        )
        try:
            conn.executescript(script)
        except Exception:
            conn.executescript("ROLLBACK;")
            raise
        newly.append(name)
    return newly
