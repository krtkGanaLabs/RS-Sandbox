"""Generated changes on a local branch: refuse dirty trees, commit only the step's files."""

from __future__ import annotations

import subprocess

import pytest

from redsquirrel.changes.git_workspace import GitRefused, GitWorkspace, commit_message, slug


def _repo(tmp_path):
    def git(*args):
        return subprocess.run(["git", *args], cwd=tmp_path, check=True, capture_output=True,
                              text=True).stdout.strip()
    git("init", "-q", "-b", "main")
    git("config", "user.name", "Test")
    git("config", "user.email", "test@example.invalid")
    (tmp_path / "a.cpp").write_text("int x = 1;\n")
    (tmp_path / "b.cpp").write_text("int y = 1;\n")
    git("add", ".")
    git("commit", "-q", "-m", "init")
    return git


def test_branch_then_commit_only_the_changed_file(tmp_path) -> None:
    git = _repo(tmp_path)
    workspace = GitWorkspace(tmp_path)
    assert workspace.ensure_branch("llmgen/x-1") == "llmgen/x-1"
    (tmp_path / "a.cpp").write_text("int x = 2;\n")
    (tmp_path / "notes.txt").write_text("untracked, must not be committed\n")
    workspace.commit(["a.cpp"], "fix(core): set x to 2")
    assert git("log", "-1", "--pretty=%s") == "fix(core): set x to 2"
    assert git("show", "--name-only", "--pretty=") == "a.cpp"
    assert git("rev-parse", "--abbrev-ref", "HEAD") == "llmgen/x-1"


def test_refuses_a_tree_with_uncommitted_work(tmp_path) -> None:
    _repo(tmp_path)
    (tmp_path / "b.cpp").write_text("int y = 99;\n")   # the person's own edit
    with pytest.raises(GitRefused):
        GitWorkspace(tmp_path).ensure_branch("llmgen/x-1")


def test_commit_message_keeps_team_format_or_falls_back() -> None:
    assert commit_message("feat(ui): add panel", ["a"]) == "feat(ui): add panel"
    assert commit_message("changed stuff", ["src/a.cpp"]) == "chore: apply reviewed change to src/a.cpp"
    assert slug("Fix the Retry logic!") == "fix-the-retry-logic"
