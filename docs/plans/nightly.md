# Nightly flows (Phase 2)

Status: plan. The acceptance walk `tests/ui/nightly.rsui` is written first and frozen; code follows it.

## What a person gets
A person sets up one check that runs by itself every night inside RedSquirrel and finds the answer on Home in the morning: did it pass,
what broke since yesterday, what is only flaky, and what needs a decision. Everything runs on this machine; nothing is sent anywhere.

## Where it lives
A **Nightly** section in the Tests place (beside Static, Integration, Reports). It shows the schedule, the steps, the last and next run,
**Run now**, **Cancel** while a run is on, and a list of past nights. The result shows as a **Morning report** card on Home and as a
report page opened with **Open report**.

## The flow preset "Nightly check"
A normal flow preset (the flow editor can open and change it). Steps, in order, each one optional except the last:
1. **Build** the branch, or **Use the installed build**.
2. **Run suites by tier**: fast, merge, full, nightly. The list comes from `tests/ui/suite.json` (tiers) and the TestBench suites; unit tests first.
3. **Static analysis** on the branch.
4. **Scale benchmark** (off by default; needs the generated repository, see docs/testing/windows-suite.md).
5. **Morning report**: always runs, even when an earlier step failed or was cancelled. Writes `report.md` and `report.json` under the app data
   folder (`nightly/<date>/`) and posts the Home card.

The suite step reuses the TestBench engine (suites, dashcam, axis trace, approval, combined summary) through the existing run-suite node.
A suite that is not approved is listed as "waiting for approval" and does not run.

## The Morning report
* Overall: Passed / Failed / Stopped by you, and when it ran and how long it took.
* Per-suite table: name, tier, passed, failed, flaky, skipped, time.
* **New since last night**: failures that did not fail the night before (the previous `report.json` is the baseline).
* **Flaky**: failed, then passed on the rerun. Named, never counted as a clean pass. One rerun per failed test.
* **Freezes** found by the freeze watch, with the step.
* **Screenshots awaiting approval**: changed or new golden pictures, linked to the existing accept flow. Nothing is accepted by the night.
* **Slow steps** against the baseline (more than 20% and 40 ms slower, same rule as the scale run).
* Links to the failing screenshots, opened in the app.

## Scheduling
* Settings: a time of day and the days of the week (default 02:30, Mon to Fri), on or off. Stored with the app settings.
* The app drives it: a timer in the app starts the flow when the time comes. There is no OS scheduler and no service. If the app is closed at that time, nothing runs.
* **Catch-up:** on start, if the last due time was missed and no run has happened since, run once (never several). The card says "Caught up".
* Shows **Last run** and **Next run**. **Run now** starts the same flow at once and does not move the schedule.
* Only one nightly run at a time. A second start is refused with a short message.

## Safety and lanes
* Runs on the TaskHub **Background** lane; clicks stay quick. The freeze watch applies as to any work.
* **Cancel** stops the current step, skips the rest except the Morning report, and the status reads "Stopped by you".
* Offline: no network call. It never pushes, and it never writes to Azure DevOps (no ADO logging line) unless a person presses a button and answers a **Confirm** dialog that says what will be sent.
* RS Guard still checks every APACE line; a nightly run never starts motion unless the bench file already allows it.

## Tests
* Unit tests: schedule arithmetic (next run, days, catch-up once), report builder (new failures, flaky), cancel.
* UI acceptance: `tests/ui/nightly.rsui` (merge tier, frozen) with stub suites; no real build or APACE.
* Stubs: a demo suite set of five stub suites; one has a failing test, one test fails the first time and passes on rerun, and a slow mode lets Cancel hit a run.

## Order of work
1. Schedule model and clock (pure C++, tested). 2. Report builder. 3. Preset and stub suites. 4. Nightly section. 5. Home card. 6. Catch-up and Cancel.
