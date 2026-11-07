"""Keep generated changes on their own local branch, one commit per approved step.

Rules, all enforced here:

* never touch a working tree with uncommitted changes - the person's own work
  is never mixed into a generated commit;
* never push, fetch or talk to a remote - only local ``git`` commands run;
* commit only the files the approved proposal changed.
"""

from __future__ import annotations

import os
import re
import subprocess
from pathlib import Path

COMMIT_FORMAT = re.compile(r"^(feat|fix|refactor|test|docs|chore)(\([\w./-]+\))?: \S.{0,99}$")


class GitRefused(RuntimeError):
    """The working tree is not in a state where a generated change may be applied."""


def slug(text: str, limit: int = 32) -> str:
    words = re.sub(r"[^a-z0-9]+", "-", text.lower()).strip("-")
    return words[:limit].rstrip("-") or "change"


def commit_message(summary: str, rel_paths: list[str]) -> str:
    """The proposal's summary when it already has the team format, else a safe default."""
    first = (summary or "").strip().splitlines()[0] if summary and summary.strip() else ""
    if COMMIT_FORMAT.match(first):
        return first
    target = rel_paths[0] if len(rel_paths) == 1 else f"{len(rel_paths)} files"
    return f"chore: apply reviewed change to {target}"


class GitWorkspace:
    def __init__(self, root: Path) -> None:
        self.root = Path(root)

    def _git(self, *args: str, check: bool = True) -> str:
        env = {**os.environ, "GIT_TERMINAL_PROMPT": "0"}
        done = subprocess.run(["git", *args], cwd=self.root, env=env, capture_output=True,
                              text=True, timeout=30)
        if check and done.returncode != 0:
            raise GitRefused(f"git {' '.join(args)} failed: {done.stderr.strip()[:300]}")
        return done.stdout.strip()

    def is_repository(self) -> bool:
        try:
            return self._git("rev-parse", "--is-inside-work-tree", check=False) == "true"
        except (OSError, subprocess.SubprocessError):
            return False

    def current_branch(self) -> str:
        return self._git("rev-parse", "--abbrev-ref", "HEAD")

    def uncommitted(self) -> list[str]:
        """Modified or staged tracked files. Untracked files do not block."""
        lines = self._git("status", "--porcelain").splitlines()
        return [line[3:] for line in lines if line and not line.startswith("??")]

    def ensure_branch(self, name: str) -> str:
        """Switch to ``name``, creating it from the current HEAD. Refuses on a dirty tree."""
        dirty = self.uncommitted()
        if dirty:
            raise GitRefused("uncommitted changes in " + ", ".join(dirty[:5]) +
                             " - commit or stash them first; generated changes go on their own branch")
        if self.current_branch() == name:
            return name
        exists = self._git("rev-parse", "--verify", "--quiet", f"refs/heads/{name}", check=False)
        self._git("switch", name) if exists else self._git("switch", "-c", name)
        return name

    def undo_last(self, prefix: str) -> tuple[str, str]:
        """Move a generated branch back by its newest commit; returns (commit, subject).

        The commit is not deleted, so :meth:`redo` can move the branch forward again.
        """
        branch = self._generated_branch(prefix)
        head = self._git("rev-parse", "HEAD")
        own = self._git("rev-list", "HEAD", "--not", f"--exclude={branch}", "--branches").split()
        if head not in own:
            raise GitRefused(f"nothing on {branch} to undo")
        subject = self._git("log", "-1", "--format=%s", head)
        self._git("reset", "--keep", "HEAD~1")
        return head, subject

    def redo(self, commit: str, prefix: str) -> str:
        """Move the branch forward to a commit undone before; returns its subject."""
        branch = self._generated_branch(prefix)
        if self._git("rev-parse", f"{commit}^") != self._git("rev-parse", "HEAD"):
            raise GitRefused(f"{branch} changed since the undo, so redo is not safe")
        self._git("reset", "--keep", commit)
        return self._git("log", "-1", "--format=%s", commit)

    def _generated_branch(self, prefix: str) -> str:
        branch = self.current_branch()
        if not branch.startswith(prefix):
            raise GitRefused(f"undo and redo only move {prefix} branches; you are on {branch}")
        dirty = self.uncommitted()
        if dirty:
            raise GitRefused("uncommitted changes in " + ", ".join(dirty[:5]) + " - commit or stash them first")
        return branch

    def commit(self, rel_paths: list[str], message: str) -> str:
        """Commit exactly these files; returns the short commit id."""
        self._git("add", "--", *rel_paths)
        self._git("commit", "-m", message, "--only", "--", *rel_paths)
        return self._git("rev-parse", "--short", "HEAD")
