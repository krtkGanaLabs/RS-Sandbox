# PR review job (agent engine, step 4)

Status: built (job `RSCore/Agent/RedSquirrelReviewJob.*`, eval `RSCore/Eval/RedSquirrelReviewEval.*`, the Review eval tab in Tests). Not built: model-made findings, API findings, posting findings to Azure DevOps, and review of a PR from another repository. The acceptance walk `tests/ui/prreview.rsui` (frozen, merge tier) is written before the code.
Builds on `agentpacket.md` (packet, result intake), `agentbranch.md` (agent branch, commit cards), `agentjobs.md` (runner, budgets, journal, Jobs place)
and `agenttools.md` (read tools, sandbox, targeted tests).

## The idea
The first real job. Input: a branch (or PR). Output: a findings card, and nothing else. The job reads, never writes: no worktree, no commit, no
Azure DevOps post. A finding can lead to a fix, but the fix is a separate Task job that the person starts ("Fix this"). The model is decided after
measuring: the job runs on rules, plus an optional local-model step that only explains and ranks. Nothing leaves the machine.

The measure comes first. A set of known review cases, scored as found / missed / invented, tells us what the rules alone do before any model is added.

## Steps (the `agent-review-pr` preset, extended)
Today the preset is Start, `pr.context small`, `agent.loop 8` (stub model), `human.show Review findings`. It stays one preset; the Agent loop plans the
steps and the loop's check for every step is "read tools only". New planned steps (the plan is fixed for this job, not model-made, so every run
has the same journal):

| # | Step | Read tools used (journal `tool`) | Result |
|---|---|---|---|
| 1 | Changed functions | `git.diff`, `file.read` | list of changed functions per file with line ranges (from the packet `files[].functions`, checked against the diff) |
| 2 | Callers | `symbol.callers` | callers of each changed function; marks changed functions with no test caller |
| 3 | PR checks | `pr.checks` | rule hits on the changed lines (the team rules, e.g. thread, naming, guidelines) |
| 4 | Analysers | `static.run` | analyser findings on the changed files (built-in checks always; MSVC / clang-tidy only when they ran, noted as "not run" otherwise) |
| 5 | Heuristics | `file.read`, `index.search` | small extra rules over changed functions and callers (below) |
| 6 | Targeted tests | `tests.targeted` | which tests cover the change and why; results only if the host runs them |
| 7 | Explain and rank (optional) | none (model slot) | one-sentence reason and an order; skipped when the slot is `rules` |
| 8 | Collect findings | none | merge, dedupe, keep findings on changed lines (or on a caller of a changed function), save the result |

That is 8 steps, equal to the default Review budget (8 steps / 10 minutes / 20000 tokens). Rules alone use 0 tokens. A `change` call is refused by the
sandbox ("review jobs do not change files"), as step 3 built it. The first six steps run on the Background lane; step 7 is the only one that waits on a
model.

## How findings are made
* **rules** (always on): the output of `pr.checks` and `static.run`, kept only on lines the branch changed (any line of a changed function counts as
  changed for a defect that the function now has; an older finding in an untouched function is dropped). Source `rules`.
* **heuristics** (rules too, source `rules`, rule id starts `h-`). First set, deliberately small:
  * `h-naming-local`: a local variable with an underscore in a changed function (the demo's `last_target`).
  * `h-raw-new`: `new` / `delete` or `malloc` / `free` in a changed function (the guidelines rule "no raw new/delete").
  * `h-no-test`: a changed or new function with no caller that is a test (severity `note`).
  * `h-callers-changed-signature`: a changed signature whose callers were not changed in the same branch.
* **local model** (optional step 7): it never adds a finding. It writes the `reason` sentence and a `rank` (1 = look first) for findings that already
  exist. A model sentence that names a symbol or file the index does not know is cut and the rule text is shown instead (the same "made up" test as
  AnswerEval). Findings that were explained carry `source=local` on the reason only; `rule` and `source` of the finding stay `rules`. If a model is
  asked to find defects on its own, that is a later experiment and its findings would be `source=local` and show a "model" chip; not part of this step.
* **api**: the packet field exists (`source=api:<name>`) so the card can show it. The API executor is off; no api finding is made in this step.

## Finding format
One object per finding, saved in the result file (extends `AgentResultFinding`; the old fields keep their names, unknown fields are ignored by older readers):

| Field | Meaning |
|---|---|
| `id` | `<rule>@<path>:<line>` (stable, used for dedupe and for "Fix this") |
| `path`, `line` | file and 1-based line, shown as `src/Watcher.cpp:9` |
| `rule` | rule id (`thread-unlocked-member`, `naming-class`, `h-raw-new`, ...) |
| `severity` | `error`, `warning`, `note` (the rule's own) |
| `reason` | one or two plain sentences: what is wrong and why it matters (rule text, or the model's sentence when `explained_by=local`) |
| `evidence` | the changed line(s) as written (at most 3 lines) plus, when used, the caller or test that points at it (`called from Foo::Bar, no test`) |
| `source` | `rules`, `local` or `api:<name>`; where the finding itself came from |
| `explained_by` | `rules` or `local`; where the reason sentence came from |
| `confidence` | `high` (a team rule or analyser hit on a changed line), `medium` (a heuristic, or a hit in a changed function but not on a changed line), `low` (ranking guess) |
| `rank` | order on the card, 1 first: severity, then confidence, then rule group (risky constructs, concurrency, guidelines, naming, heuristics), then path |

The card shows findings sorted by rank, a source chip per finding and the button **Fix this** next to each. A finding can be hidden (the existing Hide
and Undo); hidden findings are not counted as reported in the next run's compare.

**Dedupe.** Two findings are the same when they have the same `path` and `rule`, and their lines are within 3 of each other (the delete after the new in the same function is one finding, line of the first). Or the same path and line and the same meaning across tools (`detached-thread` from the PR checks and from the analyser is one finding; the higher severity and the more specific rule win, both sources are listed in `evidence`). A finding the person already hid on this branch stays hidden.

## "Fix this" (a Task job from a finding)
Button on a finding. It builds a Task packet (`agent-task-step`) whose `findings[]` holds only that finding and whose `task.title` is
`Fix: <rule> in <path>:<line>`, the `origin` is the same branch. The Task job runs as in `agentbranch.md`: its own `agent/<job>-<id>` branch and worktree,
step by step with Continue, tests run for the change, one commit per accepted step with its test, shown as a commit card. The person's branch is
never changed (checkout, index and HEAD stay as they are). The agent branch starts from the tip of the reviewed branch, not from the person's HEAD, so the fix sits on top of the PR being reviewed; other Task jobs still start from the person's HEAD. The Review job's findings are not edited. The Task job does not post anything. The one-Task-per-repo rule applies and its refusal text is
shown on the card.

## Evaluation set
`tests/eval/reviews.json` (next to `answers.json`). Cases are built from seeded slips on new branches of the focus demo repo (`tests/ui/fixtures/focus_repo.sh`, branches `story/2201` to `story/2205`, added after the
existing ones, which are unchanged; every slip carries a `// demo: <rule>` comment). The demo world repo has the same kind of slips, but the Windows queue has no working
`world` maker yet, so the eval and the walk use focus. The person's checked-out branch stays `story/1114-mine`.

Case file:

```
{ "id": "R01", "repo": "focus-demo", "base": "origin/master", "branch": "story/2201-retrigger-review",
  "expect":  [ { "path": "src/Watcher.cpp", "line": 9, "rule_any": ["thread-unlocked-member"] } ],
  "allowed": [ { "path": "src/Watcher.cpp", "rule_any": ["naming-member"] } ],
  "must_not": [ { "path": "src/Axis.cpp", "line": 5 } ],
  "line_slack": 2 }
```
* `expect`: a finding counts as **found** when the path is equal, the line is within `line_slack` (k, default 2) and the rule is one of `rule_any`.
* `allowed`: real but unseeded findings (a path plus a rule, or a line range). They count neither found nor invented.
* `must_not`: places a report must not name (older code, unchanged lines). A finding there is **invented**, and is listed apart as "forbidden".
* **invented** = any finding that matches no `expect` and no `allowed` (so it also catches a rule that fires where nothing is wrong).
* **missed** = an `expect` entry with no matching finding.

First set, N = 6 (5 seeded defects, 3 clean cases):

| Case | Branch | Seeded finding(s) expected | Notes |
|---|---|---|---|
| R01 | `story/2201-retrigger-review` | `src/Watcher.cpp:9` `thread-unlocked-member`; `src/RetriggerState.h:2` `naming-class`; `src/Axis.cpp:7` `h-naming-local` | three own commits, three defects; `mCount` naming is allowed; `h-naming-local` and `h-raw-new` are the two heuristic cases |
| R02 | `story/2202-search-thread` | `src/Search.cpp:6` `thread-never-joined` | `Cost` (src/Path.cpp) without a test: allowed (`h-no-test`) |
| R03 | `story/2203-timing-log` | `src/Timing.cpp:6` `h-raw-new` | the delete on line 8 dedupes into the same finding |
| R04 | `story/2204-calc-twice` | none | clean: a new function with its test and parentheses on the return; any finding is invented |
| R05 | `bugfix/1174-empty` | none | no commit of its own: the job must say "nothing to review", zero findings |
| R06 | `story/2205-calc-comment` | none | clean: a comment line only |

The line numbers above come from the fixture as written; the scorer test builds the focus repo and checks that each `expect` line holds the seeded text
(so a changed fixture breaks the case file loudly, not quietly).

**Scorer.** `ScoreReview(case, findings)` returns per case: found, missed (with the entries), invented (with the findings, and which were "forbidden"), seconds, steps used,
tokens used, source of the reasons. A run is a list of rows plus the totals `Found x of y`, `Missed`, `Invented`, `Seconds`, `Tokens`, and a one-line score
`Score 4 of 5 found, 1 invented`. Pure RSCore, in `RSCore/Eval/RedSquirrelReviewEval.*`, next to AnswerEval, reusing its saved-run store pattern
(`ReviewEvalStore`, `<app data>/revieweval/<date and time>.json`, one file per run, oldest to newest by name) and its compare:
`vs last run: +1 found, -1 invented, -0.4 s` (moves only; `vs last run: no change`; `vs last run: none yet`).

**Runner.** `ReviewEvalService` runs the cases one after the other on the Background lane. It needs no UI: for each case it checks out the branch read-only
(a detached worktree of the demo repo under the app data, like the Review job's read-only checkout), runs the same Review job (preset steps, rules
only unless the slot is `local`), reads the result file and scores it. Time and budget used come from the job record, so the eval measures the real job.

**Command.** `review-eval` (CLI / command registry, class `read`) and the UI action `review.eval` (`source=rules|local`, default rules). It prints one row per
case and the score line. Result also in Tests > Review eval (a table: Case, Branch, Found, Missed, Invented, Time, Tokens; the score line; "vs last run").

## First targets (to be revised after the first measured run)
These are first targets, not guarantees; the first honest run sets the baseline and the numbers may move either way.
* Rules alone, whole set: found at least 80 % of the expected entries (at least 4 of 5).
* Invented: at most 1 per case, 0 on the clean cases R04 to R06, and no "forbidden" finding anywhere.
* Time: at most 10 s per case on the demo repo; tokens 0 with the rules slot; steps within the default budget (8).
* The local model slot, when measured: found must not drop, invented must not rise (it only explains); time and tokens are reported next to the rules run.
  The model stays in the job only if the reason sentences read better in a person's check, not because the numbers moved.
* A case that fails a target is kept in the set (never removed to pass).

## Order of work
1. Finding format, dedupe and the scorer with the case file and the saved runs (pure RSCore; tests: found / missed / invented, slack, allowed, must_not, dedupe, compare text, fixture line check).
2. The extended preset steps and the rule-only Review job on top of the read tools; heuristics `h-*`.
3. Findings card with source chips, Hide, Review with agent button on the review page; "Fix this" starts the Task job with the finding in its packet.
4. `ReviewEvalService`, `review.eval`, `review-eval`, Tests > Review eval; then the optional explain / rank step on the local slot (fake server in tests).

## Status of open areas
Model-made findings (a model that looks for defects on its own): not built, a later experiment. API findings: not built. Posting findings to Azure DevOps:
a separate button with a Confirm, not part of this step. Applying a fix to the person's branch: the person does it by hand from the agent branch.
Review of a PR from another repo than the open one: not built. MSVC Code Analysis findings appear only where the analyser ran; the merge-tier eval uses the built-in checks.
