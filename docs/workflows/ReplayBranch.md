# Replay a branch onto the latest master

When `master` moves underneath your branch in a way git cannot see through (a pull request squashed into one commit, a
history rewrite), a plain rebase or merge replays or conflicts on changes that are already there. Replaying copies only
your own commits, oldest first, onto a new branch made from the server's `master`, and leaves your old branch untouched.

RedSquirrel does this in **Git › Update branch** (the Git place on the rail; also reachable from your branch on
**PR › Home**), and as two playbooks under **Playbooks › Git, changes**: *Replay branch (guided)* and *Replay branch (with setup)*.
The Git place's **Overview** shows the base it found (the upstream, `origin/HEAD`, then `main`, `master` or `develop`) and
the backup branches; **Branches** can delete a local `backup/` branch after a confirm, never a remote branch.

## When to use it

| Situation | Use |
| --- | --- |
| `master` only gained new commits; your commits are not in it | `git rebase origin/master` or a merge |
| Some of your commits reached `master` through another pull request (squashed, cherry-picked) | Replay |
| Your branch has commits you added and reverted again | Replay (skip both) |
| You want the old branch kept exactly as it was while you try | Replay (it works on a new branch, with a backup) |

## The steps

1. **Check.** The right repository, your branch checked out, `git status` clean. Uncommitted changes stop it.
2. **Fetch.** `git fetch origin`. Only the server's branches move.
3. **Back up.** `git branch backup/<branch>-<date>`, then compare the two hashes (`git rev-parse <branch> <backup>`).
   Nothing writes before the backup is made and verified.
4. **List your commits** (`git log --first-parent --no-merges --oneline origin/master..<branch>`) and decide what to skip.
5. **Start a new branch** from `origin/master` and check that `HEAD` is that commit.
6. **Cherry-pick in groups, oldest first.** Consecutive commits that touch the same files go together. On a conflict:
   read it, resolve each file, `git add -- <file>`, `git -c core.editor=true cherry-pick --continue`.
7. **Verify.** Clean status, `git diff origin/master --stat` lists only your own files, then build and run the tests
   (and the machine test where there is one).
8. **Push** only when everything passes. RedSquirrel never pushes; it shows the command to copy.

At any point **Abort** puts everything back: the cherry-pick is aborted, the original branch is checked out at its
commit, the new branch is deleted and the backup stays.

Every step shows the exact command and what git said, both to copy. Every step that writes waits for its **Confirm**
button, and runs in the background (it shows in Activity).

## The two judgment points

**Which commits to skip.** The list marks each commit with a reason to look at:

- *already in master (certain)*: the same patch is in `master` (`git cherry` marks it with `-`). Skip it.
- *maybe squashed (check)*: a `master` commit has the same subject (or lists it in its message), or touches the same
  files with mostly the same lines. Compare the two; skip it when `master` has the change. A commit picked anyway that
  has nothing left to apply is skipped by itself, with a note.
- *add/revert pair*: a commit and the commit that reverts it. Skip both.

**How to resolve each conflict.** For every conflicted file the page shows each region three ways: `master` (already on
the new branch), the text before both changes, and yours. Keep master, keep yours, keep both (master's lines first),
or open the file in your editor; then mark it resolved and continue.

## The setup

A repository can describe its own replay in `.redsquirrel/replay.json` (shared with the team), or each person in
`UserData/replay.json` under `repositories.<folder>` (or `repositories.default`). Every field is optional:

```json
{
  "$schema": "rs-schema/replay.schema.json",
  "remote": "origin",
  "mainBranch": "master",
  "backupPattern": "backup/<branch>-<date>",
  "newBranchPattern": "<branch>-replay",
  "conflictRules": [ { "glob": "generated/**", "take": "master" } ],
  "build": ["cmake", "--build", "out/build", "--config", "Release"],
  "test": ["ctest", "--test-dir", "out/build"],
  "checklist": ["Run the machine test", "Check the generated files once more"]
}
```

Build and test commands are a program and its arguments, never a shell line. A conflict rule proposes a side for the
files it matches; a person still confirms it.

## The playbooks

- **Replay branch (guided)** needs no setup: the steps as plain playbook steps, a question at each judgment point (which
  commits to skip; resolve the conflicts, then continue or abort) and an approval before the first write and before the
  new branch.
- **Replay branch (with setup)** reads the setup, applies its conflict rules, and after verifying runs its build and
  tests behind an approval. It has a *Proposal* step where a model may propose the commits to skip (greyed out in Phase 1); the person
  still answers and approves.

Both playbooks end with the push command to copy. **Copy steps** on the page (or the `replay_steps` command) writes the same
steps as Markdown, with or without the setup, for a colleague or a model to follow outside the app.
