# Promote TestBench (gamma → beta)

1. Copy `gamma/TestBench` to `beta/TestBench`. It is standalone and uses `beta/RSGuard` and `third_party`. Nothing in RSCore or the UI changes.
2. Build and test:
   `cmake -S beta/TestBench -B build/beta-TestBench -A x64 && cmake --build build/beta-TestBench --config Release && build\beta-TestBench\Release\TestBenchTests.exe`
3. Commit: `feat(testbench): integration test engine with suites, approvals, APACE steps and reports`

## Wiring (main chat, later)
- **Test panel (UI):** sessions → suites → tests with trust (draft/approved/changed), Run, a live step log, run.json reports, a statistics table (pass rate, flaky, new failure, p95) and screenshots. Settings: environment from bench.json (read-only display), and a nightly schedule toggle (the `rstest schedule` line).
- **RS commands:**
  - Navigate tier: `test_list`, `test_history`, `test_stats`.
  - Change tier: `test_import` (an agent drafts a suite into `<data>/suites`, always as a draft).
  - Approve tier: `test_approve` (a person only), `test_run`.
- **MCP / export to agent:** expose `test_list`, `test_stats` and `test_import` only. Agents never approve or run motion.
- **PR review panel:** a widget with the latest windows-check run for the PR's commit (JUnit summary plus failures).
