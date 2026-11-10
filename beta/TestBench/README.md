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

Tests take `tags`, `retries`, `timeout` and `matrix` (one test per row). Suites take `setup`, `teardown` (always runs) and `onFailure` (evidence). Variables: `${repo}`, `${run}`, `${stamp}`, `${environment}`, plus the variables the suite declares (a person can override them with `--var`).

## Safety
- A suite runs only with a person's approval, pinned by the SHA-256 of the suite and its scripts. Any change makes it a draft again.
- `bench.json` (in the data folder) belongs to the person at the PC. It sets the environment (`simulation`/`testbench`), the probes and the stop lines. Suites cannot loosen it.
- Every APACE line goes through RS Guard. Motion, GUI and edit lines run only after the probe confirms the environment. "Ask" lines run only as approved literal lines and are re-probed afterwards. Refused lines never run.
- On a testbench, the stop lines are sent when a moving test fails or a run aborts.

## CLI
`rstest list | check <suite> | approve <suite> | run <suite...> [--session S] [--tag T] [--var n=v] [--junit f] | history | stats | schedule <suite> --at HH:MM`
Data folder: `%LOCALAPPDATA%\RedSquirrel\TestBench`. Suites live in `<repo>/.redsquirrel/tests` and `<data>/suites`. Each run writes `run.json`, `report.md`, `junit.xml` and screenshots. History goes to `history.jsonl`.

Starter suites: `suites/windows-check.json` (the Windows hand test) and `suites/apace-sim-smoke.json`. Bench template: `bench.example.json`.
