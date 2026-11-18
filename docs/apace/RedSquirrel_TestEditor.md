# RedSquirrel — Test Editor (context for the main repo)

Status: partly built. The Test nodes and Logic nodes that exist are Test/Assert, Test/Readback, Test/RunSuite, Test/TestStep, Test/TestListen, Test/NightlyStep and Logic/And, Or, Not, Compare and Switch, and the Test editor is under Chains › Tests. Runs in the editor are simulated and machine steps are stubbed. Setup, Call, WaitEvent, Teardown, Keyword and the generated verb catalogue are not found in the code; they need the APACE hook (Phase 2). Start with the panels (section 7) and use stubbed data until the Test node kinds exist.
Section 12 records how this fits the code that already exists; read it before building.

## 1. Goal
Run black-box tests of APACE from RedSquirrel. Tests drive the machine only through the existing APACE remote-control hooks (the MCP server) and the GUI. They watch events and logs and grade the results against spec. Nothing runs inside the real-time loop.

- Tests are **flows** (shown as Chains in the UI). They use the same runner, checkpoints, Approval, Cancel and XML as agent flows.
- The file type is `<APACE FileType="RedSquirrelTest" Version="1.0">`, stored in `.redsquirrel/tests/` (shared) or the user folder.
- Tests are built mostly from generated and template nodes, not placed node by node.

## 2. Layers (keyword-driven)
| Layer | Meaning | Source |
|---|---|---|
| Atomic | One remote-control verb (MoveAbs, GetState, Home, …) | Generated from the verb catalogue (see 12.2) |
| Keyword | Composite node with ordered, editable steps and a "+ step" button. Can expand into a subflow | Library, C++ index, or user |
| Test | Keywords plus logic nodes between Start and End | Templates, user, or LLM draft |
| Suite | Setup, a list of tests, Teardown, and an optional data table (one run per row) | Test Sets view |

## 3. Node kinds (registry paths)
Register them like the existing nodes: `Register<T>("Test/…")`, with `typeDescription` and `typeSummary`.

| Path | Pins / properties |
|---|---|
| `Test/Setup` | mode Sim/Real, requires homed, checks interlocks. Out: Ok / Fail |
| `Test/Call` | verb, JSON args with `{{value}}` placeholders, Writes. Wraps the Tool node |
| `Test/WaitEvent` | state or alarm, timeout. Out: Done / Timeout / Error |
| `Test/Readback` | positions, following error, RTC timestamps, read after the move from controller logs or buffers |
| `Test/Assert` | value, operator, expected, tolerance; or a time window on the RTC clock; or an alarm code. Out: Pass / Fail |
| `Test/SequenceAssert` | expected ordered states, e.g. Idle→Busy→Done, checked against the recorded event list |
| `Test/Keyword` | name, parameters, steps[] (each step: a node type plus properties), editable inline |
| `Test/Teardown` | always runs: stop, clear errors, safe position |
| `Logic/And`, `Logic/Or`, `Logic/Not` | combine Pass/Fail inputs |
| `Logic/ForEach` | over a list (axes, valves, data rows). Binds `{{item}}` |
| `Logic/Repeat` | N times, for soak tests |
| `Logic/Parallel`, `Logic/Join` | fork and wait for all |
| `Logic/Try` | body plus Finally (Teardown) |

Approval already exists. In Real mode the runner adds an Approval before every motion `Call` by itself.

## 4. Generation from the index
- **Verb catalogue:** store the verbs as facts (verb, arguments, read-only or motion). This fills the Atomic palette and gives argument checks.
- **Axis types:** classes derived from the axis base classes give one keyword group per type (Linear, Rotative/Periodic, MultiAxis).
- **Process Manager:** the node registry and process/routine XML files give "Run node X" and "Run process Y" keywords, with pins from their properties.
- **Enums** (valve commands, alarm codes, states) become dropdowns.
- **Verb ↔ handler links** (from the resolver) give each node a "covers" list. That powers "tests affected by this change" (`ImpactOfFile`) and shows handlers no test reaches.

## 5. Starter templates
1. **Smoke:** connect → state Idle → read all axes.
2. **Move & Verify:** ForEach axis, move to A and B, then And[tolerance, time window, no alarm].
3. **Retrigger:** start a move → WaitEvent(Busy) → new target → WaitEvent(Done) → check the final position and that no error occurred.
4. **Abort & Recover:** stop mid-move → clear errors → re-home → move.
5. **Sim/Real switch:** home → switch mode → Assert homed == false.
6. **Error injection:** an invalid input through an allowed path → expected alarm → recovery.
7. **Soak:** Repeat N × Move & Verify, with drift checked against a baseline.

Example (periodic axis, shortest path):
```
Setup[Sim, Home] → Call MoveAbs(R, 350°) → WaitEvent(Done)
  → Call MoveAbs(R, 10°) → WaitEvent(Done, 3 s)
  → And[ Assert pos ≈ 10° ± 0.01, Assert travel = +20°, Assert no alarm ]
  → Try.Finally Teardown
```

## 6. Data and storage
- The suite file holds `tests[]` (paths), `tags[]`, `setup`, `teardown`, `dataTable` (columns plus rows) and `stopOnFail`.
- Runs and steps are stored per run (see 12.1 for where):
  - run: id, suite, test, mode, started, finished, result, baseline id
  - step: run id, node id, row, value, expected, result, RTC timestamp, message
- Exports: JUnit XML for CI, and an HTML report through the Atlas or rs-html.

## 7. Panels (ImGui, on RSCore through the bridge worker)
| Panel | Content |
|---|---|
| **Test Sets** (left) | Tree of Suites > Tests, a tag filter, a Sim/Real switch, Run buttons (selected / tag / suite / affected by change), and a status dot per test |
| **Test Canvas** (centre) | The flow canvas with the Test and Logic palette, grouped as Atomic / Keywords by group / Logic / Templates. Keyword nodes expand inline |
| **Inspector** (right) | Properties of the selected node. Keyword step list with add, remove and reorder. Schema-driven fields and dropdowns |
| **Data Table** (centre tab) | Rows for the suite's data-driven runs |
| **Results** (bottom) | Grid of test × row or axis, step log, timing chart and compare-to-baseline |

Start order for the panels: Test Sets (static list from the file system) → Results (from fake run rows) → Inspector → Canvas.

## 8. Safety rules (checked by our client, not trusted to the server)
- Read-only verbs are always allowed.
- Motion verbs are allowed only when Setup says Sim, or in Real after an Approval.
- Interlocks and the emergency stop stay with APACE. No node can bypass them.
- A validator checks pins, schemas and the safety rule before every run, including LLM-drafted tests.

## 9. LLM role
It drafts tests only from existing palette nodes and templates, using a story or a row from the test overview. It fills in parameters and arranges nodes. Output is always reviewed in the editor and must pass the validator.

## 10. Open points
- Does the remote-control hook push events, or only answer polls? WaitEvent depends on it. Polling has to be capped and must not run during motion.
- Format of the existing test overview (Excel / wiki / ADO), for the importer that maps entries to templates.
- Status: simulation first. Real-machine runs and GUI parity tests come later.

## 11. Build order
1. Verb catalogue indexer (read-only)
2. Panels on stub data
3. Call, WaitEvent and Assert nodes in Sim
4. Readback, Teardown and the Logic nodes
5. Keyword node and templates
6. Real mode with Approval
7. Impact → tests
8. LLM drafting and the importer

## 12. How it fits what exists (main chat, 2026-11-10)
1. **One test system, not two.** TestBench (`beta/TestBench`) already has suites (`rs-testsuite/1` JSON), sessions, approval pinned by hash, run history, statistics and the `app` step that runs UI scripts. The Test Editor's flows become one more TestBench step kind, `flow`, so a Suite stays a TestBench suite whose tests point at `RedSquirrelTest` flow files. History, approval and statistics come for free; the run and step rows go into TestBench's store, not new parallel tables.
2. **The verb catalogue comes from the hook, not MCP `tools/list`.** The remote-control MCP exposes about seven tools (`apace_do` sends any verb); the real verbs live in the TCP hook's registry (`help`, `list`). The catalogue reads those, and each verb's class (read / GUI input / process edit / config / motion / stop) comes from the RS Guard verb table, so safety and tests share one table.
3. **WaitEvent:** the hook already has `wait_for`, `wait_gone` and `autowait`. Use them first; poll only as a fallback, capped, never during motion.
4. **Canvas: no new library.** RedSquirrel already has a flow canvas (the Chains editor and graph canvas, with tidy layout and the Cards palette planned). Building the Test Canvas on it keeps one look, one XML and no extra dependency that has to match APACE's ImGui 1.93 WIP. `imgui_node_editor` is not needed.
5. **Timing chart:** check whether APACE's `ExternalLibraries` already carries ImPlot; if not, draw it with our own chart widgets (the sparklines and bars of the PR mockups) instead of adding a library.
6. **Where it lives in the UI:** tests are flows, so the Chains place gets a Chains · Tests switch: Test Sets left, canvas centre with the Data Table as a tab, Inspector right, Results at the bottom.
7. **Generation from APACE** (axis types, node registry, enums) runs on the person's own index of APACE on the work laptop; nothing about APACE is analysed elsewhere.
