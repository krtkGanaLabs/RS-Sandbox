# Nightly summary job (agent engine, step 6d)

Status: built (core, eval via gtests, job, Jobs card, buttons, do-action, ui state). The acceptance walk `tests/ui/nightlysummary.rsui` (frozen, merge tier) was written before the code; it has not been run on a Windows build yet.
Builds on `triage.md` (it reuses the grouping, the known-flaky check and the last-green range), `nightly.md` (the reports it reads) and `agentjobs.md` (runner, journal, Jobs place).

## The idea
Every morning there is a Nightly report, and the person asks the same things: did it pass, what is different from last night, is this the flaky one again,
did it get slower, what went in. The summary job answers them on one card. It is a Review-kind job on the Background lane: rules only (the model column of the
journal says `rules`, 0 tokens), read tools only, no worktree, no commit, nothing sent anywhere (no push, no network, no Azure DevOps).

Input: the newest Nightly report, or the one chosen (`report=latest` or the report number), and the reports before it. Buttons: **Summarize** on the Morning report
page (any report, passed or failed) and on the Jobs place (the newest report); the do-action `nightly.summary report=latest|<n>`. The job's title is
`Nightly summary <report start>`.

## Steps (fixed; 6 steps + the "Collect findings" row = 7 of the Review budget of 8)
| # | Step | Read tool (class `read`) | Result |
|---|---|---|---|
| 1 | Read the reports | `nightly.report` | the chosen report and the older ones, newest first |
| 2 | Group failures | `triage.group` | the failed tests of the report, grouped by signature (Triage code) |
| 3 | Compare the nights | `nightly.history` | new, fixed, still failing; flaky list (Triage code) |
| 4 | Check timings | `nightly.timings` | slowest suites; changes over 20 % against the median of the last 5 reports |
| 5 | Count commits | `git.log` | commits in the range |
| 6 | Write the summary | `summary.write` | the markdown |

## What the card says
* **Headline**: `Green` (the report passed and nothing failed), `N failures in M groups` (M = Triage groups: failures with one signature are one group), or
  `Didn't run` (the run was stopped, or no suite ran).
* **Since the previous night** (the newest older report that was not stopped; its start is shown): tests are compared by name (suite stripped, like the flaky check).
  * *New failures*: failed now, did not fail in the previous report (a flaky test that failed again is new and carries its flaky label).
  * *Fixed*: failed in the previous report, passes now (its suite ran tonight; if it did not run, nothing is claimed). Shows for how many nights it had failed.
  * *Still failing*: failed in the previous report and now; shows `N nights` (consecutive reports, tonight included; a report where the run was stopped or the suite
    did not run neither counts nor breaks the streak). A test that fails night after night is a streak, not a flaky test.
  * With no previous report the section says so.
* **Flaky**: the failed groups the Triage flaky check marks (failed in an older report of the last 10 and passed in another), without the streaks, and the tests the
  report itself lists as flaky (failed, passed on the rerun). `flaky, seen k of n`, the same numbers as in the triage card.
* **Timings** (only when the report holds durations, i.e. a suite with a time above 0; else `No timings in these reports`): the slowest suites (top 3) and every
  suite whose time differs from the median of the same suite in the last 5 older reports by more than 20 % and 40 ms (needs 3 of them), e.g.
  `unit-merge 0.9 s, +125 % against 0.4 s`. Otherwise `No suite changed by more than 20 %`.
* **Commits in range**: for a failed night the commits after the last green report (the same range as triage), for a passed or other night those after the previous
  report: `3 commits since the last green night (2026-11-15 02:30)`. No commit recorded or no repository: `unknown`.
* **Links**: *Triage failures* (only with failures; starts the triage job on this report), *Open report* (the Morning report page of it), *Copy summary* (markdown on the clipboard).

The markdown has the same sections: `# Nightly summary <start>`, the headline, `## Since the previous night`, `## Flaky`, `## Timings`, `## Commits`.

## Ui state (keys of the newest summary job)
`summary_job_name`, `summary_model` (rules), `summary_tokens` (0), `summary_read_only`, `summary_change_calls`, `summary_headline`, `summary_new`, `summary_fixed`, `summary_still`
(counts of tests), `summary_new_tests`, `summary_fixed_tests`, `summary_still_tests` (comma separated, sorted), `summary_still_nights` (nights of the first still-failing test),
`summary_flaky`, `summary_commits` (-1: unknown), `summary_has_timings`, `summary_timing_changes`, `summary_triage_button` (enabled / none), and `summary_pushed=no`,
`summary_network=no`, `summary_ado=no`.

## Walk
`do "agent.stub_nightly_fail"` seeds five reports (see `triage.md`): the summary of the newest is `4 failures in 3 groups`, 3 new, nothing fixed or still failing,
1 flaky (`seen 2 of 5`), 3 commits. `report=3` (11-14, passed) is `Green` with Io.ReadsBackSmall fixed. `nights=7` adds two later nights: the summary of 11-18 is
`3 failures in 3 groups`, 2 new, 1 fixed (Watcher), 1 still failing for 3 nights (Axis), 1 flaky (`seen 3 of 7`) and unit-merge 125 % slower.

## Order of work (done)
1. This plan, the frozen walk and the seeded later nights (this commit).
2. Core `RSCore/Nightly/RedSquirrelNightlySummary.*` (diff of nights, streaks, timings, markdown) + gtests.
3. The job, the Jobs card, the buttons, the do-action and the ui state keys.

## Not built
A model-written wording; a weekly or trend view over more than the kept reports; sending the summary anywhere (mail, chat, Azure DevOps); per-test timings (the reports hold suite times only).
