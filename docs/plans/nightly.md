# Nightly flows (Phase 2)

Status: the schedule, the report and the real run are built. The acceptance walk `tests/ui/nightly.rsui` (frozen) still runs on the stub suites; outside the demo world the same section runs the real check described under "The real run".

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

## The real run
Run now, the timer and the flow preset start one and the same run (`RSCore/Nightly/RedSquirrelNightlyReal.*`). Every child program goes through one
runner on the Background lane; Cancel kills the current child and its children, the rest is skipped and the Morning report says "Stopped by you".
Logs are written to `nightly/<date>/logs/` and linked from the report; click-script pictures and reports to `nightly/<date>/ui/<script>/`.
* **Build.** *Use the installed build* (default: the running exe's folder, the step reads "off") or *Run the build command* (setting
  `nightly_build_command`, e.g. `cmake --build out/build/x64-release --config Release`, with a 2 h limit). A failed build ends the step as failed and the
  suites as "skipped: build failed" (the old binaries are never tested as if they were new).
* **Run suites** has three parts, each a row in the report with its own state, time and logs:
  * *Unit tests:* `RSCoreTests`, `RedSquirrelTests`, `RedSquirrelGearRecorderTests` and `DreyTests`, whichever exist next to the build, each with
    `--gtest_output=json:<file>`. Per-test pass/fail/skip comes from the JSON. A failed test is rerun once with `--gtest_filter=<names>`: passes
    then is **flaky**, fails again is **failed**. A crash or a timeout is one failed test (`<exe>.crash`, `<exe>.timeout`), never a silent pass.
  * *Click-through tests:* `tests/ui/suite.json`; the chosen tier (`nightly_tier`, default nightly = all) runs its scripts and those of the lower
    tiers, in the queue's order. Each script is a child process `RedSquirrelApp --script <file> --shots <dir> --repo <fixture>` with the script's
    `limit` as its time limit and its own empty app-data folder. `report.json` gives the counts; a freeze or an ImGui error fails the script;
    changed or new golden pictures are listed under "Screenshots awaiting approval" (nothing is accepted by the night). A script with no report fails.
    Fixtures use git bash exactly as the queue does (`tests/ui/fixtures/*.sh`, a fresh one per script): focus, replay/git, guidelines, world
    (world and llama need `nightly_llama_folder`). A maker that cannot be prepared marks the script "skipped: maker <name> not available: <why>".
  * *TestBench suites:* `rstest run` from the build folder with the bench config (`nightly_testbench_config`; its folder is the data folder) and
    the suites in `nightly_testbench_suites` (empty: session Nightly). Without a bench config or `rstest` the part reads "skipped: TestBench not set up: ...".
    A draft or changed suite is listed as waiting for approval. The check never starts APACE itself: only a suite's own approved `app_start` step,
    through RS Guard and the bench file, can.
* **Static analysis.** Tests > Static's built-in checks with the team rules on the files the branch changed against its base, findings kept for the changed lines
  only (`logs/static.md`). An error finding fails the step. The external analysers (MSVC, clang-tidy, cppcheck) are not part of the night yet.
* **Scale benchmark** (off by default; `nightly_steps` lists what is on). Generates the repository with `tests/scale/gen_scale_repo.py`, runs `RSScaleTests`
  with `REDSQUIRREL_SCALE_REPO` set (it compares with `tests/scale/baseline.json`) and removes the repository. Skipped with the reason when Python or `RSScaleTests` is missing.
* Settings (Nightly section, stored as `nightly_*`): tier, build mode and command, steps, repository (`nightly_repo`, default the open one),
  TestBench config and suites, llama.cpp folder, git bash path.
* **Report.** The per-suite table lists unit executables and each click script; "New since last night" compares with the previous real report (the demo has
  its own folder); flaky, freezes, pictures awaiting approval and slow steps and suites (more than 20% and 40 ms) as before; skipped rows say why.
* **Flow preset "Nightly check"** (Tests, `tests-nightly-check`): `nightly.step:build > suites > static > scale > report`, then Show. Each node is a step of the
  same run (`NodeNightlyStep`); a failed step does not stop the chain and the report node, or any node that sees Cancel, writes the Morning report.
  It shows in the Flows library and in the Home suggestions like any beta preset.
