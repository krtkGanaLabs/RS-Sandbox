# TestBench — the integration test engine (beta)

C++ only. No Python, no MCP, no shell. Suites are JSON (`rs-testsuite/1`), grouped by `session`. Agents draft suites, and a person approves them.

## Steps (`"do"`)
| Step | What it does |
|---|---|
| `run` | Runs a program with `args`. `expect`/`reject` regexes apply to its output; it can check `exitCode` (null = any) and save output with `saveAs`. Also `timeout`, `maxSeconds`, `cwd`, `soft`. |
| `script` | Runs a `.ps1` inside the repo (hashed into the approval) |
| `expect_file` / `wait_for` | A file exists or appears (`newerThanRun`, `seconds`) |
| `log_mark` / `expect_log` | Marks a log's end, then checks only what came after it |
| `wait`, `set`, `note`, `screenshot` | Pauses, sets a variable, adds a note to the report, or takes a desktop BMP (Windows, logged-on session) |
| `apace` / `apace_expect` / `apace_wait` | Sends one line to APACE's remote-control hook (127.0.0.1:8790); can check the reply and poll it until it matches |
| `app` | Runs `RedSquirrelApp --script <path.rsui> --shots <run>/ui-N` (program in `args[0]`, default `RedSquirrelApp`). The `.rsui` is hashed into the approval like a `.ps1`. The app's `report.json` decides: any failed click or check fails the step, naming the line. Screenshots and `report.md` stay in the run folder. Starter: `suites/ui-smoke.json`. |
| `app_start` / `app_stop` | Starts a program that `bench.json` names (`"program": "apace"`), then waits until it is ready (the hook answers, a log line appears, or no wait). Stopping asks the program to close, then ends it after its `stopSeconds`. A suite never names an .exe, and the run closes whatever it started. |
| `apace_process` | Runs an **existing** APACE process (`"process": "Calibrate"`). The process must be in the catalog (the process files) and in what APACE lists now. The step opens and starts it, then follows APACE's log by time stamp until it is done, logs an error, or times out; on an error or a time-out it pauses and resets the process. It keeps the log lines, an axis trace (CSV and a chart) and the replies. Nothing is imported, edited or deleted. |

Tests take `tags`, `retries`, `timeout` and `matrix` (one test per row). Suites take `setup`, `teardown` (always runs) and `onFailure` (evidence). Variables: `${repo}`, `${run}`, `${stamp}`, `${environment}`, plus the variables the suite declares (a person can override them with `--var`).

## APACE processes, logs and evidence
- `rstest processes` lists the existing processes; `rstest draft-processes` drafts one test per process into `<data>/suites/apace-processes.json`. A person approves it before it runs.
- The process files are read by `TestBench/ProcessCatalog.cpp`, which is **a stand-in parser** for now (Name attribute, `<Node` elements). Replace that one file for the real format.
- The log is read by time stamp (`log.timestamp`; `yyyy-mm-dd hh:mm:ss[.fff]` and `dd.mm.yyyy hh:mm:ss[,fff]` work as they are). Lines without a stamp stay with the line above. `log.line` optionally splits each line into time, level, source and text.
- **Dashcam:** the desktop at up to 5 frames a second, at half size on wide screens, kept in memory for the last `dashcamSeconds`. It is written as PNG files only when a test fails. Screenshots are PNG files too.
- **Axis trace:** `evidence.traceLines` (read lines only) are polled at `traceHz` while a process runs. The result is a CSV and an SVG chart in the report.
- `fake_apace` is a stand-in for the hook. It answers ping, get, sysinfo, log.file, process.list/open/start/pause/reset and screenshot, and writes a log with time stamps. Its processes end well, end with an error (a name holding "Fail"), or never end (a name holding "Hang"). The tests use it, and you can try suites with it on a PC without APACE.

## Safety
- A suite runs only with a person's approval, pinned by the SHA-256 of the suite and its scripts. Any change makes it a draft again.
- `bench.json` (in the data folder) belongs to the person at the PC. It sets the environment (`simulation`/`testbench`), the probes and the stop lines. Suites cannot loosen it.
- Every APACE line goes through RS Guard. Motion, GUI and edit lines run only after the probe confirms the environment. "Ask" lines run only as approved literal lines and are re-probed afterwards. Refused lines never run.
- On a testbench, the stop lines are sent when a moving test fails or a run aborts.

## CLI
`rstest list | check <suite> | approve <suite> | run <suite...> [--session S] [--tag T] [--var n=v] [--junit f] | history | stats | schedule <suite> --at HH:MM | processes | draft-processes`
Data folder: `%LOCALAPPDATA%\RedSquirrel\TestBench`. Suites live in `<repo>/.redsquirrel/tests` and `<data>/suites`. Each run writes `run.json`, `report.md`, `junit.xml` and screenshots. History goes to `history.jsonl`.

Starter suites: `suites/windows-check.json` (the Windows hand test) and `suites/apace-sim-smoke.json`. Bench template: `bench.example.json`.
