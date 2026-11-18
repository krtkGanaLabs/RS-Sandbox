# Regression bisect job (agent engine, step 6b)

Status: built (core, job, Jobs card, triage button, do-actions, ui state). The acceptance walk `tests/ui/bisect.rsui` (frozen, merge tier) was written before the code; it has not been run on a Windows build yet.
Builds on `triage.md` (the card that starts it), `agentbranch.md` (worktrees under the app data folder, the person's repository is never touched),
`agentjobs.md` (runner, journal, budgets) and `agenttools.md` (the read tools `build` and `tests.run`).

## The idea
A test fails in the newest Nightly report and passed in the last green one. Between the two reports lie a few commits. The bisect job finds the first
commit at which the test fails: it checks commits out in its own worktree, builds, runs the one test, and halves the range until one commit is left.
It reads and runs; it never writes to your repository: no commit, no push, no Azure DevOps, nothing leaves the PC. It is a Review-kind job on the
Background lane (rules, no model: 0 tokens).

## Input
`good` (default: the commit of the last green Nightly report), `bad` (the commit of the failing report) and `test` (a gtest filter, the test of a triage group).
Two entry points: the button **Find the commit n** on each triage card (enabled only when the group has a commit range; otherwise disabled with the reason
"No commit range: the Nightly reports before this one have no green commit" and the like), and the do-action
`bisect.start good=<sha|ref> bad=<sha|ref> test=<filter>`. Both open the started job in the Jobs place.

## Where it runs
`git worktree add --detach <appdata>/agent/<repo-key>/bisect-<id>/ <bad>`; every checkout is `git checkout --detach <sha>` in that worktree. The person's
branch, index and folder are never touched (`agent_user_head_unchanged`). The worktree is removed at the end (the job keeps its journal and result).
Decision: the halving is our own code over `git rev-list --first-parent --reverse good..bad`, not `git bisect` inside the worktree. Reason: the skip policy
(try the nearest untested neighbour), the step budget and one journal row per tried commit need to be exact and testable without git.

## Range and halving (`RSCore/Bisect`)
The range is the commits after `good` up to and including `bad`, first parent, oldest first (n commits). First the two ends are checked (journal rows with
role "good end" and "bad end"): the test must pass at `good` and fail at `bad`. Then the walk: with `lo` the newest known good (start: the good end, index -1)
and `hi` the oldest known bad (start: the bad end, index n-1) it probes `mid = lo + (hi - lo) / 2`; good moves `lo`, bad moves `hi`. When `hi - lo = 1`, `hi` is the first bad commit.
**Skip**: when a probe does not build (or the test cannot run), it is marked skip and the nearest untested neighbour is tried (`mid+1`, `mid-1`, `mid+2`, ...,
inside `(lo, hi)`). If every commit in `(lo, hi)` is skipped, the answer is ambiguous: "the first bad commit is one of ..." (like git).
**Budget**: probes <= ceil(log2 n) + 2 (the two ends are not counted; skips are), and minutes (the Review budget of 10). When the budget is reached
the card says so and shows the range that is left.

## Stops with "Needs you"
- The test fails at `good` (good is not good): "The test fails at the commit you named good (<subject>), so there is no passing commit to start from."
- The test passes at `bad`: "The test passes at the commit you named bad (<subject>), so there is nothing to find."
- An end does not build, `bad` is not after `good`, a ref cannot be read, the build/test tool is not connected here.
Needs you ends the job as Done with that sentence on the card; nothing is changed.

## Steps (fixed, so every run has the same journal; 4 planned steps + "Collect findings" = 5 of the Review budget of 8)
| # | Step | Tool (class read) | Result |
|---|---|---|---|
| 1 | Read the range | `git.log` | n commits, first parent; refs resolved |
| 2 | Check the ends | `bisect.check` x2 | good end passes, bad end fails |
| 3 | Bisect | `bisect.check` per tried commit | one row each: commit, build result, test result, time, verdict |
| 4 | Summarize | `bisect.summary` | first bad commit, why, files, the table |

`bisect.check` = checkout -> `build` -> `tests.run filter=<test>` (the existing read tools, limited to the worktree). The real executor calls them through the
tool session; where they are not connected (they have no built-in body yet) the job stops with "Needs you: the build tool is not connected here". The
scripted executor (below) fakes only build and test; checkout and git are real.

## The card (Jobs place)
"First bad commit: <sha7> <subject>", author and date, files changed, why ("The test passed at the parent <sha7> and failed here."), buttons
**Open commit** (Git history) and **Copy summary** (markdown to the clipboard), and the **Bisect table**: every tried commit -> good / bad / skip with build and test result.
On a stop: "Needs you: <sentence>" and the table so far.

## Scripted walk
`do agent.stub_bisect count=10 bad_from=7 no_build=5 nightly=yes` (focus fixture only) seeds the branch `stub/bisect-range`: N commits on top of `origin/master`
(commit k changes `src/BisectStub.cpp` to `return k;`, subject `feat(stub): bisect change k`), made in a temporary detached worktree, so your branch, index and folder
are untouched. It arms the scripted oracle: commit k is bad from `bad_from` on, and `no_build` does not build. The oracle reads `src/BisectStub.cpp` in the job's
worktree, so the checkout is real. `nightly=yes` points the failing Nightly report of `agent.stub_nightly_fail` at the new tip (last green stays `origin/master`),
so the triage card has a range of 10 commits. With the defaults the walk is: probe 5 (skip), 6 good, 8 bad, 7 bad -> first bad commit 7, 4 probes of a budget of 6.

## ui state
`bisect_job_name`, `bisect_end` (first-bad, ambiguous, budget, needs-you), `bisect_first_bad_sha`, `bisect_first_bad` (sha7, "none" when there is no answer), `bisect_first_bad_subject`, `bisect_first_bad_expected`,
`bisect_range`, `bisect_steps`, `bisect_budget`, `bisect_budget_ok`, `bisect_skipped`, `bisect_walk` ("5:skip 6:good 8:bad 7:bad"), `bisect_needs_you`,
`bisect_read_only`, `bisect_change_calls`, `bisect_tokens`, `bisect_user_head_unchanged`, `bisect_worktree_removed`, `bisect_pushed`, `bisect_network`, `bisect_ado`; on the triage cards
`triage_gN_bisect_button` (enabled/disabled) and `triage_gN_bisect_reason`.

## Order of work
1. This plan and the frozen walk (this commit).
2. Core `RSCore/Bisect/*` (range, halving with skip, budget, outcome, summary) and its gtests.
3. The job, the Jobs card, the triage card button, `bisect.start`, `agent.stub_bisect` and the ui state.

## Not built
A real build/test backend for `build` and `tests.run` (the executor seam is there); bisecting by several tests; merge commits (first parent only);
filing the result in Azure DevOps (a later Confirm).
