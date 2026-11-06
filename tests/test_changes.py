from __future__ import annotations

from pathlib import Path

import pytest

from redsquirrel.changes.apply_service import ApplyService
from redsquirrel.changes.differ import make_diff
from redsquirrel.changes.proposal_service import ProposalService, extract_code_block
from redsquirrel.domain.ids import repo_id
from redsquirrel.domain.proposals import ProposalStatus
from redsquirrel.errors import ApprovalRequired, PathEscapesRepository, ProposalStale
from redsquirrel.retrieval.slicer import safe_join
from redsquirrel.storage.repositories.chat_repo import ChatDao
from redsquirrel.storage.repositories.proposal_repo import ProposalDao
from redsquirrel.storage.repositories.repo_repo import RepositoryDao


def test_diff_counts_lines() -> None:
    diff = make_diff("a.cpp", "int a = 1;\nint b = 2;\n", "int a = 1;\nint b = 3;\n")
    assert diff.lines_added == 1 and diff.lines_removed == 1
    assert "int b = 3;" in diff.unified


def test_extract_code_block_handles_refusal() -> None:
    assert extract_code_block("I need to see the header first.") is None
    assert extract_code_block("here\n```cpp\nint x;\n```\n") == "int x;"


def test_path_containment_is_enforced(tmp_path: Path) -> None:
    (tmp_path / "repo").mkdir()
    with pytest.raises(PathEscapesRepository):
        safe_join(tmp_path / "repo", "../secret.txt")


def _setup(db, tmp_path):
    root = tmp_path / "repo"
    root.mkdir()
    (root / "a.cpp").write_text("int a = 1;\n", encoding="utf-8")
    repo = RepositoryDao(db).upsert("r", str(root))
    conv = ChatDao(db).create_conversation(repo.id, "t")
    dao = ProposalDao(db)
    return root, repo, conv, ProposalService(dao), ApplyService(dao, tmp_path / "backups")


def test_draft_cannot_be_applied(db, tmp_path) -> None:
    root, repo, conv, proposals, applier = _setup(db, tmp_path)
    p = proposals.create(repo.id, conv.id, root, "a.cpp", "int a = 2;\n", "bump")
    assert p.status is ProposalStatus.DRAFT
    with pytest.raises(ApprovalRequired):
        applier.apply(p.id, root)
    assert (root / "a.cpp").read_text() == "int a = 1;\n", "disk must be untouched"


def test_approved_proposal_applies_and_backs_up(db, tmp_path) -> None:
    root, repo, conv, proposals, applier = _setup(db, tmp_path)
    p = proposals.create(repo.id, conv.id, root, "a.cpp", "int a = 2;\n", "bump")
    applier.approve(p.id)
    applied = applier.apply(p.id, root)
    assert (root / "a.cpp").read_text() == "int a = 2;\n"
    assert applied.applied_backup_dir and Path(applied.applied_backup_dir, "a.cpp").exists()


def test_stale_proposal_refuses_to_clobber(db, tmp_path) -> None:
    root, repo, conv, proposals, applier = _setup(db, tmp_path)
    p = proposals.create(repo.id, conv.id, root, "a.cpp", "int a = 2;\n", "bump")
    applier.approve(p.id)
    (root / "a.cpp").write_text("int a = 99;  // edited by the user\n", encoding="utf-8")
    with pytest.raises(ProposalStale):
        applier.apply(p.id, root)
    assert "99" in (root / "a.cpp").read_text(), "the user's edit must survive"


def test_revert_restores_backup(db, tmp_path) -> None:
    root, repo, conv, proposals, applier = _setup(db, tmp_path)
    p = proposals.create(repo.id, conv.id, root, "a.cpp", "int a = 2;\n", "bump")
    applier.approve(p.id)
    applier.apply(p.id, root)
    applier.revert(p.id, root)
    assert (root / "a.cpp").read_text() == "int a = 1;\n"
