# Merge agent branch: a nested flow (agent engine, step 5b)

Status: step 5b built (merge tools, Merge agent branch preset, Run flow extensions, Confirm card, scripted fixtures). A nested flow that waits is realized as a blocking Confirm on the job's Background thread, not a resumable stack. The acceptance walk `tests/ui/mergeflow.rsui` (frozen, merge tier) is written before the code.
Builds on `agentbranch.md` (agent branch, worktree, commit cards), `agentjobs.md` (runner, budgets, journal), `agenttools.md` (tools, sandbox)
and `prreview.md` (a finding can start a Task job; that job can end in this merge).

## The idea
Bringing the agent's work into the person's branch is a flow of its own, **Merge agent branch**. Other flows call it with a **Run flow** node: a Task
job at its end, later bisect and triage jobs. The calling flow does not know how merging works; it hands in a branch name and gets back a status.
Everything happens in the agent worktree. The person's checkout and index are not touched until the very last step, after Confirm, and that step
is a fast-forward of the person's branch and nothing else. Nothing is ever pushed.

## The "Run flow" node
There is already a node that runs another flow inline (`NodeSubflow`, "Runs another flow as one step"). It becomes the Run flow node: same type id
(old flow files still load), shown as "Run flow", with these changes.

| Topic | Rule |
|---|---|
| Name and flow | Property `flow`, the flow's name. Lint: the flow must exist, and a flow may not call itself, directly or through others (checked by name, before any run). |
| Inputs | Property `inputs`: values handed in **by name**. Only the listed names go in (today an empty list hands in everything; for Run flow the list is required, so a nested flow never reads values by accident). |
| Outputs | Property `outputs`: values handed back by name; the nested flow's End decides their content. Only listed names come back. A name that was not written comes back empty and the node says so in its journal row. |
| Result | Done when the nested flow ends. If it ends with `status` other than `merged`-style success, the nested flow sets `end_reason`, and the Run flow node stops the parent with that reason (below). |
| Waiting | A nested flow may wait for a person (a Confirm card). Today a sub-flow cannot ("approvals belong in the outer flow"); that is dropped. The job keeps a stack (flow name, node id); the job is `Waiting for you`, the card is shown in the job view, and Continue resumes inside the nested flow. After an app restart the job is `Stopped (app closed)` as usual; jobs are not resumed. |
| Journal | The Run flow call is one row. Every row of the nested flow is a normal row with two new fields: `parent` (the `n` of the Run flow row) and `depth` (1, 2 ...). The job view indents nested rows under the parent row and names the flow. Replay shows them the same way. |
| Budgets | Shared with the parent job, not new ones. **Steps**: the Run flow call counts as **one** step of the parent; the nested rows count against the nested flow's own step cap (a property of the flow, 12 for Merge agent branch) and are shown as "nested 7 of 12". **Minutes and tokens**: nested work spends the parent's remaining minutes and tokens; time on a Confirm card is not counted, as before. Budget hit inside a nested flow stops the parent job with `Budget reached: ...`. |
| Depth | At most 4 deep (as today). Deeper: "Run flow nests more than 4 deep at <flow>; does a flow run itself?". |
| Tools and class | The nested flow runs with the parent job's tools, sandbox, worktree and job kind. A Review job cannot call a flow that changes files (the first change call is refused as always). |
| Stop | Stop job and the cancel flag reach the nested flow. |

## The "Merge agent branch" preset
Section Agent, a normal flow file the editor opens. Reads: `agent_branch` (e.g. `agent/fixempty-3fa21c`, the job's own branch). Hands back:
`merge_status` (`merged`, `needs you`, `stopped`, `declined`), `merge_branch`, `merge_tip`, `merge_reason` (empty when merged).

**Target.** The branch the person has checked out **now** (read with `rev-parse --abbrev-ref HEAD`), not the branch the job started from; the person may
have moved on. Detached HEAD: stop with "Your repository is not on a branch". The target's tip is read once and kept as `target_tip`.

| # | Step (journal name) | What it does | Tool |
|---|---|---|---|
| 1 | Check the branches | Agent branch exists, has commits beyond its base, target resolved. Nothing to merge: "Nothing to merge", status `merged`, no card. | `git.rev_parse`-style reads (`git.log`, `git.show`) |
| 2 | Make merge branch | In the agent worktree: create `agent/<job>-<id>-merge` at `target_tip` (by sha; the target branch itself is checked out in the person's folder and cannot be checked out here). Refuses if that branch already exists (never reused). | `merge.begin` |
| 3 | Merge | In the worktree: merge the agent branch into the merge branch, without committing and without fast-forward, so there is always a visible merge commit. Result: clean, or the list of conflicted files with their kind. | `merge.begin` (same call) |
| 4 | Resolve with rules | For each conflicted file: try the v1 rules (below). Each decision is a journal row with file, rule and reason. A file no rule resolves: go to Needs you. | `merge.resolve` |
| 5 | Commit the merge | One merge commit on the merge branch: subject `merge(<job>): agent branch into <target>`, body lists the agent commits and, for every resolution, file, rule and reason. Trailer `Agent-Job: <job>-<id>`. | `merge.commit` |
| 6 | Build | The `build` tool in the worktree on the merge branch. Failure: Stopped (below). | `build` |
| 7 | Targeted tests | `tests.targeted` for `git diff --name-only <target_tip> <merge_tip>`, then run them. Failure: Stopped. | `tests.targeted` |
| 8 | Review | The merge commit becomes a commit card like the agent's own (diff against the target, Why, Tests run); resolutions are listed in the card. | existing card |
| 9 | Move your branch | The **Confirm card** (below). Confirm moves the branch; Not now ends the flow with `declined`, nothing touched. | the card's action |
| 10 | Hand back | Sets the outputs. | none |

One commit per resolution would be the ideal, but git allows only one commit for a merge in progress (a partial commit is refused). So v1 makes
**one merge commit with every resolution and its reason in its body**, and one journal row per resolution. If rule resolutions ever get their own
commits, they must be made by replaying the agent commits one by one (cherry-pick), which is a different, later flow.

### The merge tools (new, `change` class, Task jobs only)
The general sandbox rule stays: `git.merge`, `git.checkout`, `git.switch` and the rest are "never allowed" for every job. The three merge tools are
the only door, they run only with the agent worktree as working folder, and they take no path or branch outside it:
* `merge.begin`: `branch_from_sha` + `merge --no-ff --no-commit`; arguments: agent branch (must be this job's), target name and sha. Refuses any other branch name.
* `merge.resolve`: path and rule; writes the resolved file in the worktree and stages it.
* `merge.commit`: commits with the generated message; `merge.abort` (used by Discard) runs `merge --abort` in the worktree.
They are journaled like every tool (class, outcome, reason) and refused for Review jobs ("review jobs do not change files").

## Conflict resolution v1: rules only
Rules apply to a conflicted file only if **every** hunk of it is covered; one uncovered hunk and the file counts as unresolved (no half files).

| Rule | Covers | Result |
|---|---|---|
| `identical-change` | both sides made the same change (same text after the change) | take either side |
| `whitespace` | the sides differ only in spaces, tabs, line endings or blank lines | take the target side's whitespace |
| `import-order` | the hunk is only a block of `#include` / `using` / `import` lines, and the two sides together are the same set of lines in different order or each added different lines | union of both, sorted the way the file's existing block is sorted; if that order is not clear: not covered |

Anything else (code logic, same line changed differently, delete versus modify, rename, binary files, `.rs`/`.xml` data files) is **not** resolved.
A model that resolves the rest comes later, behind the model slot (`rules` today, `local` / `api` later); it would add a rule `model`, each such
resolution shown in the merge commit card as "resolved by model, please read this", and it never skips Confirm. Not built.

### Needs you
The flow stops with status `needs you`. The job ends `Stopped` with `end_reason` **"Needs you: conflict in <path>"** (first unresolved file; the card
lists all of them and the first hunk of each, both sides). Nothing is touched outside the worktree: the person's branch, HEAD, index and files are as
before. The merge branch stays, and so does the worktree in its merging state, so the person can look at it (`merge_worktree_state=merging`). The
card has **Abort merge** (runs `merge.abort` and deletes the merge branch) and the usual **Open in Git place**. No Continue: resolving by hand in a
worktree is the person's own git work, and a new merge is a new run.

### Stopped (build or tests failed)
Same shape: the job ends `Stopped`, `end_reason` "Merge stopped: build failed" or "Merge stopped: tests failed (<n>)", first error shown. The merge branch
and its commit stay for inspection; nothing outside the worktree is touched.

## The final Confirm card
Shown in the job view by step 9, job `Waiting for you`:

    Move story/1114-mine to 3fa21c9 (fast-forward)
    Merge branch agent/<job>-<id>-merge: 1 merge commit, 2 agent commits, 0 conflicts. Build ok. StubTests: 1 passed.
    [Confirm move]  [Not now]

When **Confirm move** is clicked, these checks run again, right then, and the first one that fails refuses with its sentence; the card stays and nothing changes:
1. The merge tip is a descendant of the target's **current** tip (`merge-base --is-ancestor <current tip> <merge tip>`), and the target is still the checked-out branch. Else "Your branch moved on since the merge was prepared. Run the merge again." (Also the answer when the person committed in the meantime.)
2. The merge commit's second parent is still the agent branch's tip. Else "The agent branch changed after the merge was prepared. Run the merge again." (A Skip or Edit in commit review after step 3 does this.)
3. The person's working copy is clean: `status --porcelain` in the person's folder is empty, **untracked files included** (the move rewrites files; we do not guess which are safe). Else **"Your working copy has changes"** followed by "Commit or stash them, then confirm again." Confirm can be clicked again after the person cleaned up.
4. The move is done with `--ff-only` (or the guarded `update-ref`), so even if a check above were wrong, git refuses a non-fast-forward with "Not a fast-forward" and nothing moves.

All pass: if the target is the checked-out branch, `merge --ff-only <merge_tip>` in the person's folder (git itself refuses if it would overwrite
anything; its message is shown); if the target is not checked out (the flow is also called for another branch later), `update-ref refs/heads/<b> <merge_tip> <old tip>`
with the old value as guard. This is the **only** write to the person's repository in the whole flow, it is done by the Confirm card's action in the app
(not a tool; no executor can call it), it never runs `push`, `fetch`, `reset`, `rebase`, `stash` or `checkout`.
After it: the card reads "Moved story/1114-mine to 3fa21c9"; the job is `Done`.

## What is journaled
* The Run flow row, then each nested row (name, tool, class, outcome, model `rules`/`stub`, duration, `parent`, `depth`).
* One row per resolution: file, rule, reason ("only whitespace differs").
* Rows for build and tests with their short result.
* The Confirm: row "Confirm move" with outcome `confirmed`, `declined` or `refused` and the reason; a refused click is a row too.
* Job record gets `merge: { target, target_tip, branch, tip, status, reason, moved }`. `moved` is `yes` only after the fast-forward.
* Replay shows all of this and runs nothing.

## Cleanup
* After a successful move: the merge branch and agent branch stay (the commits are the product; a branch costs nothing), the worktree stays until "Remove worktree" or Discard, as in `agentbranch.md`. Nothing is deleted silently.
* Discard job: `merge --abort` if the worktree is mid-merge, then remove the worktree as before; both branches stay; Delete branch is the separate button and its Confirm names both branches.
* A merge branch that exists is never reused: a second run makes `agent/<job>-<id>-merge-2`.
* On app start, the usual `worktree prune`; records stay.

## Order of work
1. Merge tools (`merge.begin/resolve/commit/abort`) and the rules, on a temp repository: clean merge, each rule, an unresolvable conflict, a refused foreign branch name.
2. The final move (`AgentMoveBranch`): the four checks, `merge --ff-only` and `update-ref` paths, tests for dirty, moved-on, changed agent branch.
3. Run flow node: resumable nested run, `parent`/`depth` journal fields, shared budgets, lint for cycles.
4. The preset and the Task preset's last step (Start ask `merge`, default `no`, so older walks stay as they were); stubs `agent.stub_task merge=yes`, `agent.stub_conflict`, `agent.stub_dirty`.
5. Job view: nested rows, the merge commit card, the Confirm card, Needs you card.

## Status of open areas
Model-based conflict resolution: not built. Resolutions as separate commits: not built (git limit, above). Calls from bisect and triage jobs: only the
Task job calls it for now. Pushing and pull requests: never part of this flow. Merging into a branch other than the checked-out one: designed (the
`update-ref` path), not walked by the acceptance script.
