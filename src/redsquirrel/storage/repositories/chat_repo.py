from __future__ import annotations

import uuid

from redsquirrel.domain.ids import ConversationId, FileId, MessageId, RepoId
from redsquirrel.domain.models import Conversation, Message, PinnedContext, Role
from redsquirrel.storage.engine import Database
from redsquirrel.storage.repositories._common import from_db, now, to_db


class ChatDao:
    def __init__(self, db: Database) -> None:
        self.db = db

    def create_conversation(self, rid: RepoId, title: str) -> Conversation:
        cid = ConversationId(uuid.uuid4().hex)
        ts = now()
        self.db.connection.execute(
            "INSERT INTO conversations(id, repo_id, title, created_at, updated_at) VALUES (?,?,?,?,?)",
            (cid, rid, title, to_db(ts), to_db(ts)),
        )
        return Conversation(id=cid, repo_id=rid, title=title, created_at=ts, updated_at=ts)

    def list_conversations(self, rid: RepoId, limit: int = 100,
                           include_archived: bool = False) -> list[Conversation]:
        archived = "" if include_archived else " AND archived_at IS NULL"
        rows = self.db.connection.execute(
            f"SELECT * FROM conversations WHERE repo_id=?{archived} ORDER BY updated_at DESC LIMIT ?",
            (rid, limit),
        ).fetchall()
        return [self._map_conv(r) for r in rows]

    def get_conversation(self, cid: ConversationId) -> Conversation | None:
        row = self.db.connection.execute(
            "SELECT * FROM conversations WHERE id=?", (cid,)
        ).fetchone()
        return self._map_conv(row) if row else None

    def rename(self, cid: ConversationId, title: str) -> None:
        self.db.connection.execute(
            "UPDATE conversations SET title=?, updated_at=? WHERE id=?", (title, to_db(now()), cid)
        )

    def add_message(
        self, cid: ConversationId, role: Role, content: str, trace_id: str | None = None
    ) -> Message:
        mid = MessageId(uuid.uuid4().hex)
        ts = now()
        with self.db.transaction() as conn:
            conn.execute(
                "INSERT INTO messages(id, conversation_id, role, content, created_at, trace_id) VALUES (?,?,?,?,?,?)",
                (mid, cid, role.value, content, to_db(ts), trace_id),
            )
            # A new message brings an archived conversation back.
            conn.execute("UPDATE conversations SET updated_at=?, archived_at=NULL WHERE id=?",
                         (to_db(ts), cid))
        return Message(id=mid, conversation_id=cid, role=role, content=content,
                       created_at=ts, trace_id=trace_id)

    def messages(self, cid: ConversationId, limit: int = 200) -> list[Message]:
        rows = self.db.connection.execute(
            "SELECT * FROM messages WHERE conversation_id=? ORDER BY created_at LIMIT ?",
            (cid, limit),
        ).fetchall()
        return [self._map_msg(r) for r in rows]

    def recent_turns(self, cid: ConversationId, n: int = 6) -> list[Message]:
        """Last n messages, oldest-first. The agent sends only this tail to the
        model; full history stays in SQLite and never enters the prompt."""
        rows = self.db.connection.execute(
            "SELECT * FROM messages WHERE conversation_id=? ORDER BY created_at DESC LIMIT ?",
            (cid, n),
        ).fetchall()
        return [self._map_msg(r) for r in reversed(rows)]

    # -- pinned context ----------------------------------------------------
    def pin(self, cid: ConversationId, fid: FileId) -> None:
        self.db.connection.execute(
            "INSERT OR IGNORE INTO pinned_context(conversation_id, file_id, added_at) VALUES (?,?,?)",
            (cid, fid, to_db(now())),
        )

    def unpin(self, cid: ConversationId, fid: FileId) -> None:
        self.db.connection.execute(
            "DELETE FROM pinned_context WHERE conversation_id=? AND file_id=?", (cid, fid)
        )

    def pinned(self, cid: ConversationId) -> list[PinnedContext]:
        rows = self.db.connection.execute(
            """SELECT p.conversation_id, p.file_id, p.added_at, f.rel_path
               FROM pinned_context p JOIN files f ON f.id = p.file_id
               WHERE p.conversation_id=? ORDER BY p.added_at""",
            (cid,),
        ).fetchall()
        return [
            PinnedContext(
                conversation_id=ConversationId(r["conversation_id"]),
                file_id=FileId(r["file_id"]),
                rel_path=r["rel_path"],
                added_at=from_db(r["added_at"]),  # type: ignore[arg-type]
            )
            for r in rows
        ]

    @staticmethod
    def _map_conv(row) -> Conversation:  # type: ignore[no-untyped-def]
        return Conversation(
            id=ConversationId(row["id"]), repo_id=RepoId(row["repo_id"]), title=row["title"],
            created_at=from_db(row["created_at"]),  # type: ignore[arg-type]
            updated_at=from_db(row["updated_at"]),  # type: ignore[arg-type]
            archived="archived_at" in row.keys() and row["archived_at"] is not None,
        )

    @staticmethod
    def _map_msg(row) -> Message:  # type: ignore[no-untyped-def]
        return Message(
            id=MessageId(row["id"]), conversation_id=ConversationId(row["conversation_id"]),
            role=Role(row["role"]), content=row["content"],
            created_at=from_db(row["created_at"]),  # type: ignore[arg-type]
            trace_id=row["trace_id"],
        )
