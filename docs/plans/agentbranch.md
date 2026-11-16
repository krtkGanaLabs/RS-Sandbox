# Agent branch, worktree and commit review (Phase 3, step 1)

Status: steps 1 to 5 built (core: RSCore/Agent/RedSquirrelAgentBranch.*; UI: GUI_RedSquirrelAgentBranch.*); undo button, the 14 day prompt and "Remove worktree" are not built. The acceptance walk `tests/ui/agentbranch.rsui` (frozen, merge tier) is written before the code. Builds on `docs/plans/agentpacket.md`
(packet field `worktree`, the Task job, `Commit` events, result intake).

## The rules (agreed with the owner)
* A job that changes anything makes its own local branch `agent/<job>-<id>` in its own git worktree. The person's working copy is never touched.
* One logical change is one commit. Commits land only on the agent branch.
* The person reviews commit by commit: **Accept** keeps it, **Skip** drops it from the agent branch, **Edit** changes its message. Now or later; Home says "N commits waiting".
* The person merges the agent branch themselves. RedSquirrel never merges and never pushes.
* Task jobs run step by step by default: the person confirms between steps. Auto mode (`automode.md`) skips the confirm between steps and ends with one review of all commits. Review jobs never commit and never get a worktree.

## Where things live
* Worktree: `<app data>/agent/<repo-key>/<job>-<id>/` (app data = `DefaultDataFolder()`, so `%LOCALAPPDATA%\RedSquirrel` on Windows). `<repo-key>` is the repository folder name plus 8 hex of the hash of its full path, so two clones with one name do not meet.
* Job record: `<app data>/agent/<repo-key>/<job>-<id>.json` (job id, packet content id, base branch, base commit, agent branch, worktree path, commits with review state, status). The record, not git, says what was reviewed.
* Branch name: `agent/<job>-<id>`. `<job>` is a slug of the task title (max 24 chars, `[a-z0-9-]`); `<id>` is 6 hex of the job id, new for every job. A second job on the same branch gets a new id and its own worktree; the two never share one.
* Base: the person's branch tip at the moment of the first change (`git rev-parse` only; no checkout). The agent branch starts there.

## Lifecycle
1. **Send** a Task packet. Nothing is created yet (a job that finds nothing to change leaves no branch).
2. **First change**: checks (below), then `git worktree add -b agent/<job>-<id> <path> <base commit>`. The `worktree` fields of the packet and the job record are filled.
3. **Steps**: each step edits files only inside the worktree (path-checked with `InsideRoot`), runs the tests it needs there, then makes one commit. The job then pauses with a **confirm card** (below). Continue starts the next step; Stop ends the job.
4. **Review**: every commit is a card in the job view and in the "Agent branch" list on the branch page. Review can happen while the job runs, after it, or days later.
5. **Keep or discard**, per job:
   * *Keep*: the branch stays, the worktree stays until the person says "Remove worktree" or the job is older than 14 days and fully reviewed (then a Confirm appears; nothing is deleted silently).
   * *Discard job*: removes the worktree (`git worktree remove --force`, then `prune`) **and keeps the branch**, with its accepted commits. Reason: the commits are the product; a branch costs nothing; a deleted branch cannot be undone by the person. A second, separate button "Delete branch" (Confirm, names the commits that would be lost) removes the branch. A Discard with no accepted commit and nothing unreviewed offers to delete the branch in the same Confirm.
6. **Cleanup**: on app start, worktrees of records whose folder is gone are pruned (`git worktree prune`), records stay for the history list.

## Safety checks before a worktree exists (all refuse with a plain sentence, nothing created)
* The worktree path resolves (symlinks, `..`, case) to a place outside the repository folder and outside any other worktree of it. "Inside your repo folder" is refused.
* `agent/<job>-<id>` does not exist locally (`git show-ref`). If it does, refuse; never reuse, never `-B`.
* The repository is a normal repository with a readable HEAD (an empty repository is refused).
* The person's HEAD, index and working tree are not read for writing: only `rev-parse`, `show-ref`, `worktree add/remove/list` and commands run with `-C <worktree>`. No `checkout`, `stash`, `reset` or `merge` in the person's folder. The test asserts HEAD, branch and `git status` before and after.
* No `fetch`, `pull`, `push`, no remote touched. The commit identity is the person's git config; the commit message gets the trailer `Agent-Job: <job>-<id>`.
* The git runner is the existing `ProcessResult RunGit(args, timeout)` style of `RedSquirrelBranchReplay` (argument lists, no shell, one call returns what ran and what git said), on the Background lane, never the UI thread. The Git place shows the same calls in its request log.

## Commit review card
Each commit is one card, oldest first:
* Subject and body (the "why" is the body; the executor must write one), short sha, files and `+`/`-`.
* Diff (the existing diff viewer, per file, collapsed by default over 200 lines).
* Why: the step's journal note and the finding or story line it answers.
* Tests run: command, result (passed/failed/not run), counts, taken from the step's journal. A commit whose tests failed shows that in red and cannot be Accepted without a second click on "Accept anyway".
* Buttons **Accept**, **Skip**, **Edit message**. After a choice the card shows "Accepted", "Skipped" or "Edited" and the choice can still be changed until the list is closed (`Review done`).
* Summary line when all are decided: "2 commits accepted, 1 skipped" (edited ones count as accepted).

## Accept, Skip, Edit in git terms (all inside the agent worktree)
* **Accept**: no git change. The job record marks the commit reviewed.
* **Skip**: the agent branch is rebuilt without that commit. Method: in the worktree, make a temporary branch at the commit's parent, `cherry-pick` the later commits (oldest first, `-x` off, keeping author/date), then move `agent/<job>-<id>` to the temporary branch tip (`reset --hard` inside the worktree) and delete the temporary branch. Equivalent to `rebase --onto <parent> <commit>`; done by cherry-pick so no editor and no interactive rebase is needed on Windows.
* **Edit** (reword): the same rebuild with `cherry-pick` of the commit followed by `commit --amend -m <new message>`; later commits follow. The record keeps a stable change id per card (`c1`, `c2`, `c3`) and the new sha each time, so cards survive the rewrite.
* Tip commit: Skip is `reset --hard HEAD~1`; Edit is `commit --amend -m`. Both inside the worktree.
* **Conflicts on Skip** (a later commit depended on the skipped one): the rebuild is aborted (`cherry-pick --abort`), the temporary branch is deleted, the agent branch is left exactly as it was (its sha is checked before and after). The card says "Skipping this commit conflicts with #3", lists the conflicting files and the first conflict hunk, and offers: "Skip #2 and #3 together" (a new, explicit choice), or "Keep it". Nothing is resolved for the person and nothing is half done.
* Every rewrite saves the old tip in the record (`previous_tip`) and under `refs/agent/<job>-<id>/undo`, so "Undo last review change" is one `reset` in the worktree. The person's own branch is never an argument of any of these.

## "Merge it yourself"
The job view and Home say: "Branch agent/<job>-<id> is ready. Merge it yourself." Two buttons: **Copy merge command** (`git merge agent/<job>-<id>` written to the clipboard with a note of the base branch) and **Open in Git place** (selects the branch there, where the person sees the log and merges with their own tools). RedSquirrel never runs `merge`, `rebase` on the person's branch, `push` or a pull request creation in this step. Pushing or a PR from the agent branch is a later, separate step with its own Confirm.

## Step-by-step confirm card
After each step's commit the job stops in state `Waiting for you` and shows a card: "Step 2 of 3 done" (step title, the commit it made, tests run), buttons **Continue**, **Stop here**, and a link to the commit card. No timer, no auto-continue. Leaving the app keeps the job waiting; on the next start it still asks. Review of commits is independent: the person may review commit 1 while the job waits.

## Home
A card "Agent work" appears while any job has unreviewed commits: "3 commits waiting" (sum over jobs), the branch name, button **Review**. It goes away when none are unreviewed. It never counts Review jobs.

## Order of work
1. Worktree helper: checks, `worktree add/remove/prune`, job record (pure RSCore, tests on a temp repository).
2. Commit step in the Local/Stub executor (`agent.stub_task`), confirm card.
3. Rebuild helper: Skip, Edit, conflict abort, undo ref; tests including a real conflict.
4. Commit cards, summary line, Home card.
5. Merge helpers (copy command, Git place link); cleanup and the 14 day prompt.
