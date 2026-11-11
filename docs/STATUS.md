# RedSquirrel: current status

Updated 2026-11-11, 01:00. This is the one current source. Where another doc disagrees, this one is right; the others
are history.

## Where things are
| What | Where |
|---|---|
| Repository | `D:\0_Code\CodeAnalysis_Agentic\RedSquirrel`, branch `3pc-test` |
| Releases | tags `v0.9.8`, `v0.9.9`, `v0.9.10`; zips in `EXPORTED\RedSquirrel_<version>-FULL.zip` |
| Work laptop | `D:\CodeBase\repos_APACE\RedSquirrel_<version>` next to `APACE` |
| Cross-system notes | `docs/apace/RedSquirrel_APACE_Merge.md` (versions, open issues, hook plan) |
| Design canvas | the "RedSquirrel PR, Context and Memory mockups" artifact: pages PR study, Whole UI, Tests and reports |

## Versions
| Version | What it added |
|---|---|
| 0.9.8 | New shell: place rail, header session chip, status chip with the Activity drawer, squirrel badge; sessions with their own tab groups (8-tab limit, reopen); PR Home · My PRs · Reviews; Tests place with 18 static checks from tree-sitter, reports and exports (HTML, Markdown, SARIF, JUnit, CSV); `rs static`; repository tree only in Code, chats only in Ask |
| 0.9.9 | Beta FlowLogic, FlowAi, TestBenchV2; Code sections (Atlas, Walkthrough, Code view, Survey, Wiki); Ask context panel; Settings Performance, Connections and keys (masked, Credential Manager on Windows); Tests Integration editor (sample data) and PR checks on changed lines (stacked by rule, Accept/Hide/Undo); UserData files with schemas (`rs schema`), export/import |
| 0.9.10 | PR context packets (Small/Full, table of contents, not-included list, caller confidence, name-only hits) delivered by MCP `pr_context`, prompt file, context file or clipboard; flow palette grouped with Problems before a run; Tests Processes tab; flow-XML and TestBench widgets in Reviews; `test_processes`, `test_draft_processes`; agent schemas; chat tools button and Memory prompt stack (beta); frame guard for the hosted windows; linking progress; walkthrough crash fix |

## Places (the rail)
| Place | Pages |
|---|---|
| Home | repositories, search, continue where you left off |
| Ask | chats (left), conversation, context panel (right), composer with `/` tools |
| Code | Atlas · Walkthrough · Code view · Survey · Wiki; the only place with the repository tree |
| PR | Home · My PRs (Packet, Checks) · Reviews (review, Checks, Packet, widgets) |
| Tests | Static · Integration (Editor, Run, Coverage, Processes) · Reports |
| Flows | editor with the grouped palette, Problems, Add step |
| Memory | cards, pages, chats, prompt stack |
| Settings | models, Performance, Connections and keys, Your data, appearance, mode |
Activity: the status chip or the squirrel badge opens the drawer; limits live in Settings › Performance.

## Your data
`%LOCALAPPDATA%\RedSquirrel\`:
- `UserData\`: settings, sessions, prompts, pr-checks, walkthrough, wiki, test-suites, layout.ini, ui.toml, `schema\`.
  Written through a temp file with a `.bak`; no key or token is ever written there.
- `redsquirrel.db`: the index (a cache, can be rebuilt) and chats.
- `Reports\<repo>\`, `Autosave\<repo id>\`, `Flows\`, `redsquirrel.log`.
- Keys: Windows Credential Manager (other systems: for the session only).

## Tests (Linux, 0.9.10)
- RSCoreTests 284 pass, 1 skip (PowerShell script test where AllSigned blocks it); TestBenchTests 17.
- Click scripts in `tests/ui/`: smoke, pr, sessions, tests, places, settings, integration, prchecks, data, prcontext:
  all pass.
- Not checked: MSVC build of anything from 0.9.8 on; the real app target (`main.cpp` layout path); whether exports are
  useful (SARIF in Visual Studio, HTML report, JUnit in CI, packet quality).

## Running now
1. UI action registry: stable action ids behind the buttons, MCP `ui_actions`, `ui_do`, `ui_state`, `ui_wait_for`,
   script steps `do` and `expect state`, and a full panel tour with a gallery page.
2. Flow designer core (separate copy, patches against v0.9.10): Test nodes (RunSuite, Assert, Readback), APACE nodes
   (AppStart, AppStop, Process, HookLine, Probe, all through TestBench and RS Guard), Human nodes (Ask, Show),
   `flow_draft` (always a draft).

## Next
1. Flow designer UI: the Integration editor becomes the flow editor in test mode (one canvas, one runner); run view
   (live states, values on links, breakpoints, step once, dry run); PR Gather Context as a node and the PR presets as
   flow files.
2. Check exports are useful (see Tests).
3. Promote GearRecord (gamma), adapt beta/Stability's tests, port the CI run summary (gamma/rs_remote) onto TestBenchV2.
4. Memory clean-up: waits for keep/fix/remove calls on canvas board 6.
Held: Parallel/Join/Try (runner change).

## Open on Windows
- Build x64 Release, run RSCoreTests and the 10 click scripts.
- TestBench Windows parts: `StartedProgram`, desktop PNG capture, `fake_apace` on Winsock.
- `TheVerbTableClassesRawCommandsByVerb` (data missing in the Linux copy).
- Chat tools button and Memory stack in light and dark, at a narrow chat width.
- Older: Home not shown at launch; header overlapping at narrow widths; Export popup opens at the mouse; Debug abort().
- APACE does not build on the laptop under AllSigned (their pre-build script); workaround in the merge doc.

## After the GUI
MSVC fixes; the APACE hook (0.10) and the RS Guard split; model-backed chat and agent nodes; live ADO (sign-in, posting
only after a confirm); the verb catalogue from the hook for Integration; the A/B check of PR packets on past PRs.

## Decided: MCP licence and RS Guard (2026-11-11)
- The transport stays in APACE: `RemoteControl.cpp` keeps its listener and opens it only when the licence is valid, not
  expired and has the `mcp_server` feature (`McpLicence::Allowed()`); it closes it when the licence is lost. Existing
  licences have no such feature, so existing installs stay MCP-disabled.
- RedSquirrel holds policy and the log: its plugin sets the guard callback in `pump()`; every command and verdict reaches
  RS Guard and RedSquirrel's logger (log-only first, then verb class by class), with the licence check per command as the
  runtime backstop. The Netherlands team's Python MCP keeps connecting to APACE unchanged.
- Why: the licence is APACE's authority and must work without RedSquirrel installed; one small change in the owning team's
  file instead of a new endpoint; the guard already sees every command in-process; a RedSquirrel error falls back to
  APACE's own gate and log.

## Rules
- Commits `<type>(<scope>): <summary>`, no attribution lines. One writer at a time: `git status` and no `.git\*.lock`.
- `gamma/`, `theta/`, `think/` belong to other chats: read only from here.
- No code analysis on APACE outside the laptop; APACE eval cases stay private; no colleague names in the repo.
- Keys never shown or stored in plain text. RedSquirrel never pushes; ADO writes only after a confirm.
