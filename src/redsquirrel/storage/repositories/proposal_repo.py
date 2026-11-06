from __future__ import annotations

from redsquirrel.domain.ids import ConversationId, ProposalId
from redsquirrel.domain.models import Repository
from redsquirrel.domain.proposals import ChangeProposal, FileDiff, ProposalStatus, ProposedFile
from redsquirrel.storage.engine import Database
from redsquirrel.storage.repositories._common import from_db, now, to_db


class ProposalDao:
    def __init__(self, db: Database) -> None:
        self.db = db

    def save(self, proposal: ChangeProposal) -> ChangeProposal:
        with self.db.transaction() as conn:
            conn.execute(
                """INSERT INTO change_proposals(id, repo_id, conversation_id, message_id,
                        summary, rationale, status, created_at)
                   VALUES (?,?,?,?,?,?,?,?)
                   ON CONFLICT(id) DO UPDATE SET summary=excluded.summary,
                        rationale=excluded.rationale, status=excluded.status""",
                (proposal.id, proposal.repo_id, proposal.conversation_id, proposal.message_id,
                 proposal.summary, proposal.rationale, proposal.status.value,
                 to_db(proposal.created_at or now())),
            )
            diffs = {d.rel_path: d for d in proposal.diffs}

            def row(f: ProposedFile) -> tuple:
                d = diffs.get(f.rel_path)
                return (proposal.id, f.rel_path, f.original_text, f.proposed_text,
                        f.base_sha256, d.unified if d else "",
                        d.lines_added if d else 0, d.lines_removed if d else 0)

            conn.executemany(
                """INSERT INTO proposal_files(proposal_id, rel_path, original_text, proposed_text,
                        base_sha256, unified_diff, lines_added, lines_removed)
                   VALUES (?,?,?,?,?,?,?,?)
                   ON CONFLICT(proposal_id, rel_path) DO UPDATE SET
                        proposed_text=excluded.proposed_text, unified_diff=excluded.unified_diff,
                        lines_added=excluded.lines_added, lines_removed=excluded.lines_removed""",
                [row(f) for f in proposal.files],
            )
        return proposal

    def get(self, pid: ProposalId) -> ChangeProposal | None:
        row = self.db.connection.execute(
            "SELECT * FROM change_proposals WHERE id=?", (pid,)
        ).fetchone()
        if not row:
            return None
        frows = self.db.connection.execute(
            "SELECT * FROM proposal_files WHERE proposal_id=? ORDER BY rel_path", (pid,)
        ).fetchall()
        return ChangeProposal(
            id=ProposalId(row["id"]), repo_id=row["repo_id"],
            conversation_id=ConversationId(row["conversation_id"]), message_id=row["message_id"],
            summary=row["summary"], rationale=row["rationale"],
            status=ProposalStatus(row["status"]),
            created_at=from_db(row["created_at"]), decided_at=from_db(row["decided_at"]),
            applied_backup_dir=row["applied_backup_dir"],
            files=[ProposedFile(rel_path=f["rel_path"], original_text=f["original_text"],
                                proposed_text=f["proposed_text"], base_sha256=f["base_sha256"])
                   for f in frows],
            diffs=[FileDiff(rel_path=f["rel_path"], unified=f["unified_diff"],
                            lines_added=f["lines_added"], lines_removed=f["lines_removed"])
                   for f in frows],
        )

    def list_for_conversation(self, cid: ConversationId, limit: int = 50) -> list[ChangeProposal]:
        rows = self.db.connection.execute(
            "SELECT id FROM change_proposals WHERE conversation_id=? ORDER BY created_at DESC LIMIT ?",
            (cid, limit),
        ).fetchall()
        return [p for r in rows if (p := self.get(ProposalId(r["id"]))) is not None]

    def set_status(self, pid: ProposalId, status: ProposalStatus,
                   backup_dir: str | None = None) -> None:
        self.db.connection.execute(
            "UPDATE change_proposals SET status=?, decided_at=?, applied_backup_dir=COALESCE(?, applied_backup_dir) WHERE id=?",
            (status.value, to_db(now()), backup_dir, pid),
        )
