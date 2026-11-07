"""Memory entries go stale with their file; retention archives and deletes on schedule."""

from __future__ import annotations

from datetime import timedelta

from redsquirrel.agent.loop_workflow import session_tiers
from redsquirrel.agent.tools.catalog import MEMORY, READ
from redsquirrel.storage.engine import Database
from redsquirrel.storage.migrator import migrate
from redsquirrel.storage.repositories._common import now, to_db
from redsquirrel.storage.repositories.memory_repo import MemoryDao
from redsquirrel.storage.retention import apply_retention


def _db(tmp_path):
    db = Database(tmp_path / "t.db")
    migrate(db)
    with db.transaction() as conn:
        conn.execute("INSERT INTO repositories(id, name, root_path, parser_backend, created_at) "
                     "VALUES ('r', 'repo', '/x', 'treesitter', ?)", (to_db(now()),))
        conn.execute("INSERT INTO files(id, repo_id, rel_path, language, size_bytes, sha256, mtime_ns) "
                     "VALUES ('f', 'r', 'a.cpp', 'cpp', 1, 'hash-1', 0)")
    return db


def test_memory_entry_goes_stale_when_its_file_changes(tmp_path) -> None:
    db = _db(tmp_path)
    memory = MemoryDao(db)
    memory.add("repository", "decision", "retry stays at 3", repo_id="r",
               source_path="a.cpp", source_hash="hash-1")
    memory.add("user", "preference", "answers in English")
    assert [e.stale for e in memory.recall("r")] == [False, False]
    with db.transaction() as conn:
        conn.execute("UPDATE files SET sha256 = 'hash-2' WHERE id = 'f'")
    entries = {e.content: e for e in memory.recall("r")}
    assert entries["retry stays at 3"].stale and not entries["answers in English"].stale
    assert [e.content for e in memory.recall("r", query="retry")] == ["retry stays at 3"]


def test_retention_archives_idle_chats_and_deletes_old_traces(tmp_path) -> None:
    db = _db(tmp_path)
    old, fresh = to_db(now() - timedelta(days=40)), to_db(now())
    with db.transaction() as conn:
        conn.execute("INSERT INTO conversations(id, repo_id, title, created_at, updated_at) "
                     "VALUES ('old', 'r', 't', ?, ?), ('new', 'r', 't', ?, ?)", (old, old, fresh, fresh))
        conn.execute("INSERT INTO traces(id, started_at) VALUES ('t-old', ?), ('t-new', ?)",
                     (to_db(now() - timedelta(days=10)), fresh))
    assert apply_retention(db, 30, 7) == {"archived_conversations": 1, "deleted_traces": 1}
    assert apply_retention(db, 30, 7) == {"archived_conversations": 0, "deleted_traces": 0}
    rows = db.connection.execute("SELECT id, archived_at FROM conversations ORDER BY id").fetchall()
    assert [(r["id"], r["archived_at"] is not None) for r in rows] == [("new", False), ("old", True)]

    from redsquirrel.storage.repositories.chat_repo import ChatDao
    listed = ChatDao(db).list_conversations("r", include_archived=True)
    assert {c.id: c.archived for c in listed} == {"new": False, "old": True}


def test_memory_writes_are_offered_only_on_an_explicit_request() -> None:
    assert MEMORY in session_tiers({READ}, "Please remember that retries stay at 3")
    assert MEMORY not in session_tiers({READ}, "what does the scheduler do?")
