# Failure triage job (agent engine, step 6a)

Status: built (core, eval set, job, Jobs cards, buttons). The acceptance walk `tests/ui/triage.rsui` (frozen, merge tier) was written before the code; it has not been run on a Windows build yet.
Builds on `prreview.md` (a Review-kind job: read-only, rules only, an eval set), `nightly.md` (the Morning report it reads), `agentjobs.md`
(runner, journal, Jobs place) and `agenttools.md` (tool classes read / change / approve).

## The idea
A Nightly report that failed is a pile of lines. The triage job turns it into a few cards: one per distinct failure, each with the evidence, how
often it was seen, whether the test is known to be flaky, the commits that most likely broke it and a bug report that is ready to paste. It reads,
it never writes: no worktree, no commit, no Azure DevOps post, nothing leaves the machine. It is a Review-kind job on the Background lane and the
model column of its journal says `rules` (no model yet; a model could later only reword the draft, never add a group).

Input: the newest Nightly report, or the one chosen. Buttons: **Triage failures** on the report page of a failed report, and on the Jobs place
(enabled when the newest report failed; otherwise it says why). The job's title is `Triage Nightly <report start>`.

## Steps (fixed, so every run has the same journal; 6 steps + the "Collect findings" row = 7 of the Review budget of 8)
| # | Step | Read tool (journal `tool`, class `read`) | Result |
|---|---|---|---|
| 1 | Read the report | `nightly.report` | failed tests of the report with their suite; the report's commit |
| 2 | Collect evidence | `nightly.log` | per failure: assert message, `file:line`, stack frames, log lines around it, fail screenshots (paths) |
| 3 | Group failures | `triage.group` | failures with one signature become one group |
| 4 | Check known flaky | `nightly.history` | the last N (10) reports: same signature failed and also passed -> flaky, `seen k of n` |
| 5 | Suspect commits | `git.log` | commits between the last green report's commit and this one, ranked |
| 6 | Draft bug reports | `triage.draft` | one markdown draft per group |

## Signature and groups
`signature = test name (suite stripped) | assert file:line | normalized message`. The message is normalized so two runs of one failure match:
numbers become `#`, hex addresses `<hex>`, paths `<path>`, clock times and dates `<time>`, spaces are collapsed. Two failures with one signature
(the same test failing in two suites) are one group with `failures = 2`. Cards are ordered: not flaky before flaky, then more failures first, then test name.

## Evidence
From the suite log named in the report (`suite.log`, relative to the report folder), gtest style: the block from `[ RUN ] <test>` to `[ FAILED ] <test>`.
`<file>:<line>: Failure` is the assert location; the lines after it are the message; `at <file>:<line> in <function>` lines are the stack (top frame
first); up to 12 lines of the block (+2 before it) are kept as log lines. Fail screenshots: files in `<report folder>/screens/` whose name starts
with the test name. A failure with no log block still forms a group (location unknown, message empty).

## Known flaky
For each older report in the window (the last 10 reports including this one): a test **failed with the same signature** when its suite lists it in
`failedNames` (and, if the old log has a block, the signatures match); it **passed** when its suite ran (not waiting, not skipped) and does not list it.
Flaky = failed in an older report AND passed in at least one report of the window. Label `flaky, seen k of n`: k reports of the window failed, n reports ran it.

## Suspect commits
`git log --name-only <last green commit>..<this commit>`; the last green report is the newest older report that passed and has a commit. A commit
scores per file it touches: the assert file 5, the top stack frame's file 4, any other frame 2, a test file named like the test's fixture 3; the
scores add. Commits that score 0 are dropped; ties go to the newer commit. The card shows the top 3 with the reason ("changes src/Watcher.cpp, the
top stack frame"). No score -> "No commit in range touches these files".

## The card (Jobs place, one per group)
Title, `file:line`, chips (`2 failures`, `flaky, seen 2 of 5`), expected vs actual (the message), suspects, and the buttons, numbered like Fix this:
**Copy bug report n** (markdown to the clipboard), **Open test n** (the assert file at its line, in Code), **Open commit n** (the top suspect in the Git
history; only with a suspect), and **Create ADO bug n**, always disabled, with the line "ADO writes come later (Confirm)". **Rerun this test** is
left out: the Nightly check reruns whole suites only, and there is no single-test rerun path yet. The draft carries the command to rerun the one test
(`RSCoreTests --gtest_filter=<test>` for unit suites, `RedSquirrelApp --script tests\ui\<name>.rsui` for click scripts).

## Bug report draft (markdown)
Title `<test> fails in <file>:<line>`; sections Where (assert, stack, suite list), Nightly (report, commit, last green), Expected vs actual (message),
Evidence (log lines in a fence, screenshot paths), Suspect commits, How to rerun. Nothing is sent: the text goes to the clipboard.

## Evaluation set
`tests/eval/triage.json`: cases with the raw failures, the older reports' outcomes and the commits written inline (no git needed), and what a right
triage names: `expect` groups (test, file, line, failures, flaky, top suspect subject), `must_not` tests that must not be grouped as new. Scored as
**found / missed / invented groups** plus the **suspect hit rate** (expected top suspect among the first 3). Pure RSCore (`RedSquirrelTriageEval.*`).
Targets: found all, invented 0 on every case, suspect hit rate 100 % on the seeded cases.

## Walk
`do "agent.stub_nightly_fail"` writes five seeded reports into the demo Nightly store (the older four: one where the flaky test failed, three green; the newest failed):
4 failures = 2 of one signature (two suites) + 1 other + 1 flaky that failed once and passed in the other older reports; commits come from the focus
fixture (last green = `origin/master`, failed = tip of `story/2201-retrigger-review`, 3 commits between).

## Order of work
1. This plan, the frozen walk and its stub (this commit).
2. Core `RSCore/Triage/*` (signature, grouping, flaky, suspects, bug report) + gtests + `tests/eval/triage.json` and the eval runner.
3. The job, the Jobs cards, the buttons, the do-actions and the ui state keys.

## Not built
Model-written wording or ranking; filing the bug (ADO write, behind a Confirm, a later step); a single-test rerun; triage of reports from other machines.
