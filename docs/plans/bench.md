# Bench: one-click parallel build and test inside RedSquirrel

Status: built (core `RSCore/Bench/`, the Bench tab in Tests, settings `bench_*`, tests `RedSquirrelBenchTests.cpp`). The acceptance walk `tests/ui/bench.rsui` (frozen, merge tier, maker focus) is written before the code.
Builds on `nightly.md` (the real plan, gtest suites, the report format and store), `triage.md` and `bisect.md` (they read the report Bench writes) and
`nightlysummary.md`. Threading rules: `RedSquirrel_ThreadingModel.md` (no IO on the UI thread, results as a `Snapshot<T>`).

## The idea
The Windows watcher already builds once, runs the unit tests as parallel shards, runs the timing tests alone and starts several click scripts at a time
(`watch.ps1`: Run-Shards, Summarize-Tests). Bench does the same inside the app with one button, so a person gets the answer in minutes without leaving
RedSquirrel. It is read-only on the code: it never edits sources, git or the working copy. It writes only its own build folder, temp folders and reports.
Offline: no network, nothing pushed, nothing written to Azure DevOps.

## Run all
1. **Build** (one lane). The Bench build command (or CMake preset) in Bench's own build folder, default `<appdata>/bench/<repo-key>/build`, never the
   build folder of the person. A `cmake --build <dir> ...` line is configured (`-S <repo> -B <bench build>`, FetchContent disconnected) and built with the
   bench folder. Any other line runs as typed in the repository folder. Planned by `AgentPlanBuild` logic; run by `RunNightlyProcess`.
2. **Shards.** Each test program (gtest executables found in the bench build folder; names or globs in the setting) runs as N parallel shards:
   `GTEST_TOTAL_SHARDS=N`, `GTEST_SHARD_INDEX=i`, `--gtest_filter=-<serial filter>`, `--gtest_output=xml:<file>`. Every shard has its own `TEMP`/`TMP`/`TMPDIR`
   and `LOCALAPPDATA` folders outside any git repository (a temp folder inside a working tree makes git-based tests see the wrong repository) and
   `GIT_CEILING_DIRECTORIES` set to their parent. A lane runs its shard of every program one after the other.
3. **Serial lane.** The serial-only filter (default `SyncTest.*:LocalModelManager.*:TaskHub*`, tests that measure time) runs alone after the shards,
   one process per program, with `--gtest_filter=<serial filter>`.
4. **Scripts (optional).** Click/integration scripts of `tests/ui/suite.json` by tier, N at a time, each with its own data folders, as the Nightly check
   runs them (`UiScriptSuite` rules). Off unless the setting lists scripts or a tier.
5. **Cancel** sets one flag; every child and what it started is killed together (`RunProcess` with cancel), then the lanes show Stopped.

Lanes run on threads of their own (named `bench lane`), owned by one Background-lane task of the task hub; the UI reads a `Snapshot<BenchRun>` that the
run publishes whenever a lane changes. The UI thread never starts a process or reads a file for Bench.

## What the board shows (Tests place, tab Bench)
One row per lane (Build, Shard 1..N, Serial, Scripts) with state, progress (tests done of tests announced) and elapsed; totals (passed, failed,
skipped, wall time, test time, speed-up); the failed tests; the 10 slowest tests; links **Open report**, **Triage failures**, **Summarize** (the
Nightly report page, the triage job and the Nightly summary job on the Bench report). Buttons **Run all** and **Cancel**.

## Result: a Nightly-format report
Saved with `NightlyStore` in the Nightly store (so Triage, Bisect and the Nightly summary read it unchanged) with `kind = "bench"` and the tested
commit (HEAD of the repository). Steps: Build, Run suites (part Unit tests: one suite per test program, failed names, log `logs/unit-<program>.log`
with the shard outputs joined), Morning report. `bench.json` in the report folder keeps the lanes and the slowest tests; `report.md` gets a Bench
section. A run that changed the repository (HEAD or `git status` differs from before) says so (`bench_source_changed`): it must always be `no`.

## Learns
`<appdata>/bench/<repo-key>/history.json` keeps per-test durations (moving average over the last runs, at most 8 samples per test). The board suggests
a shard count (test time divided by the longest test or 30 s, whichever is longer, at most the cores) and lists the tests that are slow (over 2 s and
over 3 times the median) so they can be added to the serial filter or split.

## Settings (Settings > Bench)
`bench_build_command`, `bench_build_folder` (empty: the default), `bench_test_programs` (names or globs, default the four gtest programs),
`bench_shards` (0: min(4, cores/2)), `bench_serial_filter`, `bench_scripts` (tier or script names, empty: none), `bench_script_parallel` (default 2),
`bench_build_timeout_minutes`, `bench_test_timeout_minutes`, `bench_script_timeout_minutes`.

## Files
RSCore/Bench/RedSquirrelBench.{h,cpp} (settings, plan, lanes, runner, summary, history, report), RSCore/Tests/RedSquirrelBenchTests.cpp,
ui/imgui/RedSquirrel/GUI/GUI_RedSquirrelBench.{h,cpp} (board, settings card, ui actions, `bench_*` state keys).
Hooks outside new files: a `kind` field in `NightlyReport`, the Bench tab in the Tests place, `bench.*` ui actions, `bench_*` settings, CMake lists.

## Acceptance
`tests/ui/bench.rsui`: do-action `bench.stub` arms a scripted executor (a fake build and 3 shards with fixed timings, one failed test
`Axis.RetriggerKeepsTarget`, one slow test `Watcher.FullRescan`), so no compiler runs in the click test. The walk checks the board rows, totals, the
failed test, the slowest list, Open report, the Triage link, and `bench_state`, `bench_lanes`, `bench_failed`, `bench_pushed=no`, `bench_source_changed=no`.
