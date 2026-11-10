# Promote TestBench (gamma → beta)

> **v2** replaces the v1 in `beta/TestBench`. It adds starting and stopping APACE, running APACE's existing processes, reading the log by time stamp, the dashcam, the axis trace, `fake_apace`, and `rstest processes` / `draft-processes`. If v1 is already merged, apply the difference as a second commit:
> `feat(testbench): run existing APACE processes with app start and stop, logs by time stamp, dashcam and axis trace`


1. Copy `gamma/TestBench` to `beta/TestBench`. It is standalone and uses `beta/RSGuard` and `third_party`. Nothing in RSCore or the UI changes.
2. Build and test:
   `cmake -S beta/TestBench -B build/beta-TestBench -A x64 && cmake --build build/beta-TestBench --config Release && build\beta-TestBench\Release\TestBenchTests.exe`
3. Commit: `feat(testbench): integration test engine with suites, approvals, APACE steps and reports`

## Wiring (main chat, later)
- **Test panel (UI):** sessions → suites → tests with trust (draft/approved/changed), Run, a live step log, run.json reports, a statistics table (pass rate, flaky, new failure, p95) and screenshots. Settings: environment from bench.json (read-only display), and a nightly schedule toggle (the `rstest schedule` line).
- **APACE processes (panel):** a Processes tab listing the catalog (`LoadProcessCatalog`), with a **Draft tests** button (`DraftProcessSuite`; it always saves a draft). Each `apace_process` step shows its trace chart (the SVG) and its log lines.
- **The real process parser:** replace `TestBench/ProcessCatalog.cpp` only, once a real process file is at hand.
- **RS commands:**
  - Navigate tier: `test_list`, `test_history`, `test_stats`, `test_processes` (the catalog).
  - Change tier: `test_import` and `test_draft_processes` (an agent drafts a suite into `<data>/suites`, always as a draft).
  - Approve tier: `test_approve` (a person only), `test_run`.
- **MCP / export to agent:** expose `test_list`, `test_stats`, `test_processes`, `test_import` and `test_draft_processes` only. `app_start`/`app_stop` and `apace_process` run only inside an approved suite. Agents never approve or run motion.
- **PR review panel:** a widget with the latest windows-check run for the PR's commit (JUnit summary plus failures).
